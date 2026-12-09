#include "nbt/AttachmentItem.h"
#include "nbt/GunItem.h"
#include "nbt/PackItem.h"
#include "nbt/InventorySync.h"
#include "debug/InventoryWatch.h"
#include "gun/AttachmentExchange.h"
#include "gun/AttachmentCommand.h"
#include "gun/AttachmentInstall.h"
#include "gun/RefitProtocol.h"
#include "gun/SlotAdapters.h"
#include "model/InventorySlotSync.h"
#include "pack/AttachmentCompatibility.h"
#include "pack/AttachmentEffects.h"
#include "pack/BuiltInAttachments.h"
#include "nbt/AmmoItem.h"
#include "mod/TaczMod.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/SaveContext.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/Inventory.h"
#include <stdexcept>

namespace tacz::nbt {
namespace {
// Keep native Bedrock serialization (Name, Damage, WasPickedUp, etc.) intact.
// Add Java's id alongside Name so the shared NBT contract remains readable.
std::unique_ptr<CompoundTag> serialize(ItemStack const& item) {
    auto saved=item.isNull() ? std::make_unique<CompoundTag>() : item.save(SaveContext{});
    if (!saved) throw std::runtime_error("ItemStack save failed");
    (*saved)["id"]=StringTag{item.isNull() ? "minecraft:air" : item.getTypeName()};
    (*saved)["Count"]=ByteTag{item.isNull() ? 0 : static_cast<schar>(item.mCount)};
    return saved;
}
gun::AttachmentNbtAccess<CompoundTag> access(CompoundTag& root,CompoundTag const& empty) {
    return {[&root](auto const& path,auto const& key,int mode) { return readNbt(&root,path,key,mode); },
        [&root](std::string const& key,CompoundTag const& saved) { root[key]=saved; },
        [&root](std::string const& key,std::int8_t value) { root[key]=ByteTag{value}; },empty};
}
ItemStack restore(CompoundTag const& saved) {
    // Current writes carry native Name. Also accept the Java-shaped compound
    // produced by earlier API callers without rebuilding/discarding its tag.
    auto native=saved.clone();
    if (!native->contains("Name",Tag::String) && native->contains("id",Tag::String))
        (*native)["Name"]=(*native)["id"].get<StringTag>();
    return ItemStack::fromTag(*native);
}
bool isVirtualOemStack(ItemStack const& stack) {
    if (stack.isNull() || !stack.mUserData) return false;
    auto const& tag = *stack.mUserData;
    return tag.contains("VirtualOemAttachment", Tag::Byte)
        && static_cast<schar>(tag["VirtualOemAttachment"]) != 0;
}
std::string change(Player& player,int sourceSlot,std::string const& requested,bool detach,
    std::string const& virtualAttachmentId,std::optional<gun::AttachmentRejection>& rejection) {
    using namespace gun;
    bool const installVirtual = !detach && !virtualAttachmentId.empty();
    auto& inventory=player.getInventory();
    int size=inventory.getContainerSize(),gunSlot=player.getSelectedItemSlot();
    auto const& packs=TaczMod::getInstance().gunPacks();
    ItemStack beforeGun(player.getSelectedItem());
    auto state=readGun(beforeGun);
    auto entry=state ? packs.gun(state->gunId) : nullptr;
    auto root=beforeGun.mUserData ? beforeGun.mUserData->clone() : std::make_unique<CompoundTag>();
    ItemStack empty;
    auto emptySaved=serialize(empty);
    auto bridge=access(*root,*emptySaved);
    AttachmentExchangeInput input;
    input.inventorySize=size; input.gunSlot=gunSlot; input.isGun=entry && !beforeGun.isNull();
    input.locked=hasAttachmentLock(bridge.read);
    auto allowed=entry ? &entry->data.allowAttachmentTypes : nullptr;
    std::string type=requested;
    ItemStack source;
    std::optional<pack::ResourceId> attachmentId;
    auto reject = [&](AttachmentRejection why) {
        rejection = why;
        return attachmentRejectionText(why);
    };
    if (installVirtual) {
        if (!input.isGun) return reject(AttachmentRejection::NotGun);
        if (input.locked) return reject(AttachmentRejection::Locked);
        auto const slotIdx = refit::typeIndex(type);
        if (!slotIdx || !allowAttachmentType(allowed, type)) {
            return reject(AttachmentRejection::TypeNotAllowed);
        }
        attachmentId = pack::ResourceId::parse(virtualAttachmentId);
        auto attachment = attachmentId ? packs.attachment(*attachmentId) : nullptr;
        if (!attachment || attachmentCommandType(attachment->index.type).value_or("") != type
            || !pack::isAllowedVirtualOem(entry->data, *attachmentId, static_cast<size_t>(*slotIdx))) {
            return reject(AttachmentRejection::AttachmentNotAllowed);
        }
        bool const attachmentAllowed = allowAttachment(state->gunId.toString(), attachmentId->toString(),
            type, packs.ruleTags(), allowed, adapter::makeAdapterAllow(bridge.read, packs.ruleTags(), packs.adapterRules()));
        if (!attachmentAllowed) {
            return reject(AttachmentRejection::AttachmentNotAllowed);
        }
        source.reinit(std::string(pack::itemType(pack::ItemKind::Attachment)), 1, 0);
        if (source.isNull()) return "Cannot create virtual attachment item; no items changed";
        auto vTag = std::make_unique<CompoundTag>();
        (*vTag)["AttachmentId"]         = StringTag{attachmentId->toString()};
        (*vTag)["VirtualOemAttachment"] = ByteTag{1};
        source.setUserData(std::move(vTag));
        input.attachmentAllowed = true;
    } else if (!detach) {
        if (attachmentInventorySlot(sourceSlot,size)) source=inventory.getItem(sourceSlot);
        attachmentId=readAttachmentId(source);
        auto attachment=attachmentId ? packs.attachment(*attachmentId) : nullptr;
        type=attachment ? attachmentCommandType(attachment->index.type).value_or("") : "";
        input.selected={sourceSlot,attachment && source.getTypeName()==pack::itemType(pack::ItemKind::Attachment),type};
        // Java AbstractGunItem.allowAttachment: a selected slot adapter replaces the gun's allow list for this slot.
        if (entry && attachment) input.attachmentAllowed=allowAttachment(state->gunId.toString(),attachmentId->toString(),
            type,packs.ruleTags(),allowed,adapter::makeAdapterAllow(bridge.read,packs.ruleTags(),packs.adapterRules()));
    }
    input.requestedType=type;
    input.typeAllowed=allowAttachmentType(allowed,type);
    std::string key="Attachment"+type;
    CompoundTag const* installed=root->contains(key,Tag::Compound) ? &(*root)[key].get<CompoundTag>() : nullptr;
    ItemStack old;
    if (installed) old=restore(*installed);
    input.current.present=!old.isNull();
    input.current.virtualMarked=isVirtualOemStack(old);
    int freeSlot=-1;
    if (detach || (installVirtual && input.current.present && !input.current.virtualMarked)) {
        for (int slot=0;slot<size;++slot) if (slot!=gunSlot && inventory.getItem(slot).isNull()) {
            freeSlot=slot; input.freeSlots=1; break;
        }
    }
    AttachmentExchangeDecision decision;
    if (installVirtual) {
        if (input.current.present && !input.current.virtualMarked && freeSlot < 0) {
            return reject(AttachmentRejection::NoFreeSlot);
        }
        decision.rejection = AttachmentRejection::None;
        decision.type      = type;
    } else {
        decision = detach ? decideAttachmentUnload(input) : decideAttachmentRefit(input);
        if (!decision.accepted()) { rejection=decision.rejection; return attachmentRejectionText(decision.rejection); }
        if (!detach && source.mCount!=1) return "Attachment stack count must be exactly one";
    }
    // A nonempty unreadable old compound must never be silently overwritten.
    if (installed && old.isNull() && installed->contains("tag",Tag::Compound))
        return "Installed attachment stack cannot be restored; no items changed";
    ItemStack afterGun(beforeGun),afterItem;
    int itemSlot = installVirtual
        ? (input.current.present && !input.current.virtualMarked ? freeSlot : -1)
        : (detach ? freeSlot : sourceSlot);
    ItemStack beforeItem(itemSlot>=0 ? inventory.getItem(itemSlot) : empty);
    if (detach) {
        if (unloadAttachment(bridge,type,allowed)!=AttachmentWriteResult::Written) return "Cannot clear attachment NBT";
        if (decision.action==AttachmentExchangeAction::UnloadToInventory) afterItem=old;
        else itemSlot=-1;
    } else {
        auto saved=serialize(source);
        auto roundTrip=restore(*saved);
        if (roundTrip.isNull() || serialize(roundTrip)->toSnbt(SnbtFormat::Minimize)!=saved->toSnbt(SnbtFormat::Minimize))
            return "Attachment serialization round trip failed; no items changed";
        AttachmentItemInfo<CompoundTag> info{true,type,*saved};
        if (installAttachment(bridge,type,info,input.attachmentAllowed)!=AttachmentWriteResult::Written)
            return "Cannot write attachment NBT";
        if (installVirtual) {
            if (itemSlot>=0) afterItem=old;
        } else if (decision.action==AttachmentExchangeAction::InstallAndReturnOldToSource) {
            afterItem=old;
        }
    }
    std::vector<AttachmentSlotChange<ItemStack>> changes;
    int returned=0,overflow=0;
    if (type=="EXTENDED_MAG") {
        auto installedNow=readInstalledAttachments(allowed,bridge.read);
        int const capacity=attachmentCapacity(entry->data,pack::attachmentMagLevel(packs,entry->data,installedNow));
        auto exchange=exchangeMagazine(state->ammo,capacity,player.isCreative(),entry->data.reload.type,
            state->dummyAmmo,state->maxDummyAmmo);
        (*root)["GunCurrentAmmoCount"]=IntTag{exchange.magazine};
        if (exchange.dummy) (*root)["DummyAmmo"]=IntTag{*exchange.dummy};
        returned=exchange.returned;
    }
    (*root)["TaczAttachmentRevision"]=IntTag{state->attachmentRevision==std::numeric_limits<int>::max() ? 1 : state->attachmentRevision+1};
    afterGun.setUserData(std::move(root));
    changes.push_back({gunSlot,beforeGun,afterGun});
    if (itemSlot>=0) changes.push_back({itemSlot,beforeItem,afterItem});
    if (returned>0) {
        auto ammo=entry->data.ammoId ? packs.ammo(*entry->data.ammoId) : nullptr;
        if (!ammo) return "Ammo data unavailable; no items changed";
        ItemStack incoming; incoming.reinit("tacz:ammo",1,0);
        if (incoming.isNull()) return "Cannot create returned ammo; no items changed";
        auto ammoTag=std::make_unique<CompoundTag>();
        (*ammoTag)["AmmoId"]=StringTag{entry->data.ammoId->toString()};
        incoming.setUserData(std::move(ammoTag));
        int remaining=returned,limit=pack::ammoStackLimit(ammo->index.stackSize);
        // Plan against the post-exchange inventory, including the newly freed source.
        for (int pass=0;pass<2 && remaining;++pass) for (int slot=0;slot<size && remaining;++slot) {
            if (slot==gunSlot) continue;
            auto found=std::find_if(changes.begin(),changes.end(),[&](auto const& c) { return c.slot==slot; });
            ItemStack target(found!=changes.end() ? found->after : inventory.getItem(slot));
            bool vacant=target.isNull();
            if ((pass==0 && vacant) || (pass==1 && !vacant)) continue;
            if (!vacant && (target.getTypeName()!=incoming.getTypeName() || target.getAuxValue()!=incoming.getAuxValue()
                || !target.hasSameUserData(incoming))) continue;
            int count=vacant ? 0 : int(target.mCount);
            int add=std::min(remaining,std::max(0,limit-count));
            if (!add) continue;
            ItemStack next(vacant ? incoming : target); next.set(count+add);
            if (found==changes.end()) changes.push_back({slot,inventory.getItem(slot),next});
            else found->after=next;
            remaining-=add;
        }
        overflow=remaining;
        if (overflow) {
            // Keep undelivered rounds on the gun until giveAmmo acknowledges an
            // inventory insert/drop, exactly like the existing unload path.
            auto pending=changes.front().after.mUserData->clone();
            (*pending)["GunCurrentAmmoCount"]=IntTag{overflow};
            changes.front().after.setUserData(std::move(pending));
        }
    }
    auto matches=[&](int slot,ItemStack const& expected) {
        return serialize(inventory.getItem(slot))->toSnbt(SnbtFormat::Minimize)==serialize(expected)->toSnbt(SnbtFormat::Minimize);
    };
    auto write=[&](int slot,ItemStack const& value) {
        debug::invwatch::ModWriteScope scope{detach ? "attachment-detach" : "attachment-attach",slot,&inventory};
        model::writeServerInventorySlot(inventory,slot,value);
    };
    auto committed=commitAttachmentChanges(changes,write,matches);
    // Both full stack values are now committed (or restored). Same-slot tracked
    // sync updates the transaction baseline even for equal-count NBT changes.
    for (auto const& change:changes) sendTrackedInventorySlot(player,change.slot,change.before.mCount,"attachment/exchange");
    if (committed==AttachmentCommit::RollbackFailed) {
        TaczMod::getInstance().getSelf().getLogger().error("[attachment] inventory rollback failed player={} gunSlot={} itemSlot={}",
            player.getRealName(),gunSlot,itemSlot);
        return "Attachment transaction rollback failed; inventory was resynchronized, check server log";
    }
    if (committed==AttachmentCommit::RolledBack) return "Attachment transaction failed; original items restored";
    if (overflow) {
        auto expected=serialize(player.getSelectedItem())->toSnbt(SnbtFormat::Minimize);
        auto valid=[&] { return player.getSelectedItemSlot()==gunSlot
            && serialize(player.getSelectedItem())->toSnbt(SnbtFormat::Minimize)==expected; };
        int delivered=giveAmmo(player,*entry->data.ammoId,overflow,valid);
        if (delivered>0 && valid()) {
            auto pending=readGun(player.getSelectedItem());
            if (pending) { pending->ammo=overflow-delivered; writeSelectedGun(player,*pending,"attachment-ammo-return"); }
        }
    }
    return {};
}
}
RefitOutcome attachInventoryItemDetailed(Player& player,int sourceSlot) {
    RefitOutcome outcome;
    try { outcome.error=change(player,sourceSlot,{},false,{},outcome.rejection); }
    catch (std::exception const& e) { outcome.error=std::string("Attachment operation failed: ")+e.what(); }
    return outcome;
}
RefitOutcome attachVirtualOemDetailed(Player& player,std::string const& type,std::string const& attachmentId) {
    RefitOutcome outcome;
    try { outcome.error=change(player,-1,type,false,attachmentId,outcome.rejection); }
    catch (std::exception const& e) { outcome.error=std::string("Attachment operation failed: ")+e.what(); }
    return outcome;
}
RefitOutcome detachInventoryItemDetailed(Player& player,std::string const& type) {
    RefitOutcome outcome;
    try { outcome.error=change(player,-1,type,true,{},outcome.rejection); }
    catch (std::exception const& e) { outcome.error=std::string("Attachment operation failed: ")+e.what(); }
    return outcome;
}
std::string attachInventoryItem(Player& player,int sourceSlot) {
    return attachInventoryItemDetailed(player,sourceSlot).error;
}
std::string detachInventoryItem(Player& player,std::string const& type) {
    return detachInventoryItemDetailed(player,type).error;
}
}
