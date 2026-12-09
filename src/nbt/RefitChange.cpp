#include "nbt/RefitChange.h"
#include "nbt/GunItem.h"
#include "nbt/GunNbt.h"
#include "nbt/InventorySync.h"
#include "debug/InventoryWatch.h"
#include "gun/AttachmentCommand.h"
#include "gun/AttachmentInstall.h"
#include "gun/RefitChange.h"
#include "gun/RefitProtocol.h"
#include "gun/SlotAdapters.h"
#include "gun/AttachmentVariantRules.h"
#include "model/InventorySlotSync.h"
#include "mod/TaczMod.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/SaveContext.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/Inventory.h"
#include <algorithm>
#include <stdexcept>

namespace tacz::nbt {
namespace {
using namespace gun;
using namespace gun::refit;

std::string serialized(ItemStack const& item) {
    auto saved=item.isNull() ? std::make_unique<CompoundTag>() : item.save(SaveContext{});
    if (!saved) throw std::runtime_error("ItemStack save failed");
    (*saved)["id"]=StringTag{item.isNull() ? "minecraft:air" : item.getTypeName()};
    return saved->toSnbt(SnbtFormat::Minimize);
}

// Everything a change needs, read from the held stack once.
struct Held {
    Player& player;
    int slot;
    ItemStack before;
    std::optional<GunItemState> state;
    pack::GunEntry const* entry=nullptr;
    std::unique_ptr<CompoundTag> root;
    explicit Held(Player& p):player(p),slot(p.getSelectedItemSlot()),before(p.getSelectedItem()) {
        state=readGun(before);
        auto const& packs=TaczMod::getInstance().gunPacks();
        entry=state ? packs.gun(state->gunId) : nullptr;
        root=before.mUserData ? before.mUserData->clone() : std::make_unique<CompoundTag>();
    }
    NbtReader read() const {
        return [this](auto const& path,auto const& key,int mode) { return readNbt(root.get(),path,key,mode); };
    }
    bool isGun() const { return entry && !before.isNull(); }
    AllowedAttachmentTypes const* allowed() const { return entry ? &entry->data.allowAttachmentTypes : nullptr; }
};

// Compound of the stack's own tag inside the installed attachment of this slot; null if the path is missing.
CompoundTag* installedTag(CompoundTag& root,std::string const& type) {
    auto key="Attachment"+type;
    if (!root.contains(key,Tag::Compound)) return nullptr;
    auto& compound=root[key].get<CompoundTag>();
    if (!compound.contains("tag",Tag::Compound)) return nullptr;
    return &compound["tag"].get<CompoundTag>();
}

// A non-empty installed stack, whatever it is (Java: !attachmentItem.isEmpty()).
bool stackPresent(NbtReader const& read,std::string const& type) {
    std::vector<std::string> path{"Attachment"+type};
    auto count=read(path,"Count",1),item=read(path,"id",1);
    return read(path,"Count",0)==1 && count.is_number_integer() && count.get<int>()>0
        && read(path,"id",0)==8 && item.is_string() && !item.get_ref<std::string const&>().empty() && item!="minecraft:air";
}

SlotFacts slotFacts(Held const& held,std::string const& type,std::string const& installedId) {
    auto const& packs=TaczMod::getInstance().gunPacks();
    auto read=held.read();
    SlotFacts facts;
    facts.isGun=held.isGun();
    facts.locked=hasAttachmentLock(read);
    facts.typeAllowed=allowAttachmentType(held.allowed(),type);
    facts.present=facts.typeAllowed && stackPresent(read,type);
    if (auto id=pack::ResourceId::parse(installedId))
        if (auto attachment=packs.attachment(*id)) {
            auto names=std::find_if(AttachmentTypes.begin(),AttachmentTypes.end(),[&](auto const& n) { return n.constant==type; });
            facts.typeMatches=names!=AttachmentTypes.end()
                && (attachment->index.type==names->serialized || attachment->index.type==names->constant);
        }
    return facts;
}

std::string installedIdOf(Held const& held,std::string const& type) {
    auto index=refit::typeIndex(type);
    return index && held.state ? held.state->attachments[static_cast<size_t>(*index)] : std::string{};
}

// One balanced write of the held slot, verified by read-back, restored on failure. Empty = success.
std::string commit(Held& held,char const* reason) {
    auto& player=held.player;
    auto& inventory=player.getInventory();
    ItemStack after(held.before);
    after.setUserData(std::move(held.root));
    std::vector<AttachmentSlotChange<ItemStack>> changes{{held.slot,held.before,after}};
    auto matches=[&](int slot,ItemStack const& expected) { return serialized(inventory.getItem(slot))==serialized(expected); };
    auto write=[&](int slot,ItemStack const& value) {
        debug::invwatch::ModWriteScope scope{reason,slot,&inventory};
        model::writeServerInventorySlot(inventory,slot,value);
    };
    auto committed=commitAttachmentChanges(changes,write,matches);
    sendTrackedInventorySlot(player,held.slot,held.before.mCount,"refit/change");
    if (committed==AttachmentCommit::RollbackFailed) {
        TaczMod::getInstance().getSelf().getLogger().error("[refit] inventory rollback failed player={} slot={} reason={}",
            player.getRealName(),held.slot,reason);
        return "Refit change rollback failed; inventory was resynchronized, check server log";
    }
    if (committed==AttachmentCommit::RolledBack) return "Refit change failed; original item restored";
    return {};
}

RefitOutcome finish(Held& held,ChangeDecision const& decision,char const* reason) {
    RefitOutcome outcome;
    if (!decision.accepted()) { outcome.rejection=decision.rejection; outcome.error=attachmentRejectionText(decision.rejection); return outcome; }
    if (decision.write) outcome.error=commit(held,reason);
    return outcome;
}

template <class Body>
RefitOutcome guarded(Body&& body) {
    try { return body(); }
    catch (std::exception const& e) { return {std::string("Refit change failed: ")+e.what(),std::nullopt}; }
}
}

RefitOutcome setVariantDetailed(Player& player,std::string const& type,std::string const& variantId) {
    return guarded([&] {
        Held held(player);
        auto const& packs=TaczMod::getInstance().gunPacks();
        auto read=held.read();
        auto installed=installedIdOf(held,type);
        VariantFacts facts;
        facts.slot=slotFacts(held,type,installed);
        auto requested=pack::ResourceId::parse(variantId);
        facts.requested=requested ? requested->toString() : variantId;
        facts.stored=variant::stored(read,type).value_or("");
        if (requested) {
            auto rule=packs.variantRules().find(facts.requested);
            facts.known=rule!=packs.variantRules().end() && packs.variant(*requested);
            if (facts.known && !installed.empty()) facts.applies=variant::appliesTo(rule->second,installed,packs.ruleTags());
        }
        if (held.isGun() && !installed.empty())
            facts.installAllowed=allowAttachment(held.state->gunId.toString(),installed,type,packs.ruleTags(),held.allowed(),
                adapter::makeAdapterAllow(read,packs.ruleTags(),packs.adapterRules()));
        auto decision=decideSetVariant(facts);
        if (decision.accepted() && decision.write) {
            auto* tag=installedTag(*held.root,type);
            if (!tag) return RefitOutcome{"Installed attachment has no readable tag",std::nullopt};
            if (facts.requested.empty()) tag->erase(Variant);
            else (*tag)[std::string(Variant)]=StringTag{facts.requested};
        }
        return finish(held,decision,"refit-variant");
    });
}

RefitOutcome setAdapterDetailed(Player& player,std::string const& type,std::string const& adapterId) {
    return guarded([&] {
        Held held(player);
        auto const& packs=TaczMod::getInstance().gunPacks();
        auto read=held.read();
        auto installed=installedIdOf(held,type);
        AdapterFacts facts;
        facts.slot=slotFacts(held,type,installed);
        auto requested=pack::ResourceId::parse(adapterId);
        facts.requested=requested ? requested->toString() : adapterId;
        facts.stored=adapter::stored(read,type).value_or("");
        if (held.isGun()) {
            auto gunId=held.state->gunId.toString();
            auto offered=adapter::available(gunId,type,packs.ruleTags(),packs.adapterRules());
            facts.available=!facts.requested.empty() && std::find(offered.begin(),offered.end(),facts.requested)!=offered.end();
            if (!installed.empty()) {
                facts.directAllowsInstalled=allowsDirectAttachment(gunId,installed,packs.ruleTags());
                auto rule=packs.adapterRules().find(facts.requested);
                facts.allowsInstalled=rule!=packs.adapterRules().end() && adapter::allows(rule->second,installed,packs.ruleTags());
            }
        }
        auto decision=decideSetAdapter(facts);
        if (decision.accepted() && decision.write) {
            auto& root=*held.root;
            if (facts.requested.empty()) {
                if (root.contains(adapter::StoreKey,Tag::Compound)) {
                    auto& adapters=root[std::string(adapter::StoreKey)].get<CompoundTag>();
                    adapters.erase(type);
                    if (adapters.empty()) root.erase(adapter::StoreKey);
                }
            } else {
                if (!root.contains(adapter::StoreKey,Tag::Compound)) root[std::string(adapter::StoreKey)]=CompoundTag{};
                root[std::string(adapter::StoreKey)].get<CompoundTag>()[type]=StringTag{facts.requested};
            }
        }
        return finish(held,decision,"refit-adapter");
    });
}

RefitOutcome setLaserColorDetailed(Player& player,std::string const& type,int color) {
    return guarded([&] {
        Held held(player);
        auto const& packs=TaczMod::getInstance().gunPacks();
        auto read=held.read();
        LaserFacts facts;
        facts.isGun=held.isGun();
        facts.locked=hasAttachmentLock(read);
        facts.requested=color;
        std::optional<laser::Config> config;
        if (type.empty()) {
            facts.targetPresent=true;
            if (held.isGun()) {
                pack::GunDisplay const* display=nullptr;
                if (held.state->displayId) display=packs.gunDisplay(*held.state->displayId);
                if (!display && held.entry->index.display) display=packs.gunDisplay(*held.entry->index.display);
                if (display) config=laser::configOf(display->raw);
            }
        } else {
            auto installed=installedIdOf(held,type);
            facts.targetPresent=!installed.empty();
            if (auto id=pack::ResourceId::parse(installed))
                if (auto attachment=packs.attachment(*id); attachment && attachment->index.display)
                    if (auto display=packs.attachmentDisplay(*attachment->index.display)) config=laser::configOf(display->raw);
        }
        facts.editable=config && config->canEdit;
        if (auto current=laser::stored(read,type)) { facts.hasStored=true; facts.stored=*current; }
        auto decision=decideSetLaserColor(facts);
        if (decision.accepted() && decision.write) {
            auto* tag=type.empty() ? held.root.get() : installedTag(*held.root,type);
            if (!tag) return RefitOutcome{"Installed attachment has no readable tag",std::nullopt};
            (*tag)[std::string(LaserColor)]=IntTag{laser::normalize(color)};
        }
        return finish(held,decision,"refit-laser");
    });
}
}
