#include "nbt/PackItem.h"
#include "debug/InventoryWatch.h"
#include "gun/WorkbenchCraft.h"
#include "nbt/AmmoBoxItem.h"
#include "nbt/AmmoItem.h"
#include "nbt/GunItem.h"
#include "nbt/InventorySync.h"
#include "nbt/StackLimitProbe.h"
#include "ll/api/memory/Hook.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/SaveContext.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/ShortTag.h"
#include "mc/deps/nbt/Int64Tag.h"
#include "mc/deps/nbt/FloatTag.h"
#include "mc/deps/nbt/DoubleTag.h"
#include "mod/TaczMod.h"
#ifdef TACZ_CLIENT
#include "client/gameplay/ClientShooter.h"
#include "client/render/HitboxDebug.h"
#include "mc/locale/I18n.h"
#include "mc/locale/Localization.h"
#include "mc/safety/RedactableString.h"
#include "pack/ItemTooltip.h"
#include "client/ui/GunHud.h"
#include "config/RuntimeConfig.h"
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <utility>
#endif
#include "ll/api/service/Bedrock.h"
#include <type_traits>
namespace tacz::nbt {
std::optional<pack::ItemIdentity> readItemIdentity(ItemStackBase const& item) {
    if (item.isNull() || !item.mUserData || isAmmoBoxItem(item)) return std::nullopt;
    std::string const typeName   = item.getTypeName();
    bool const        isTaczItem = typeName.starts_with("tacz:");
    for (auto kind:{pack::ItemKind::Gun,pack::ItemKind::Ammo,pack::ItemKind::Attachment}) {
        if (isTaczItem && typeName != pack::itemType(kind)) continue;
        auto key=pack::identityKey(kind);
        if (item.mUserData->contains(key,Tag::String))
            if (auto id=pack::ResourceId::parse(static_cast<std::string const&>((*item.mUserData)[key]))) return pack::ItemIdentity{kind,*id};
    }
    return std::nullopt; // legacy vanilla stacks with TACZ identity stay readable
}
std::optional<pack::ResourceId> readBlockId(ItemStackBase const& item) {
    if (item.isNull() || !item.mUserData) return std::nullopt;
    if (item.mUserData->contains("BlockId", Tag::String)) {
        return pack::ResourceId::parse(static_cast<std::string const&>((*item.mUserData)["BlockId"]));
    }
    return std::nullopt;
}
std::optional<pack::ResourceId> resolvedBlockId(ItemStackBase const& item) {
    if (item.isNull()) return std::nullopt;
    auto const& typeName = item.getTypeName();
    if (!gun::workbench::isWorkbenchBlockName(typeName)) return std::nullopt;
    if (auto id = readBlockId(item)) return id;
    return gun::workbench::defaultPackBlockIdForBlockName(typeName);
}
void writeBlockId(ItemStack& item, pack::ResourceId const& id) {
    auto tag          = item.mUserData ? item.mUserData->clone() : std::make_unique<CompoundTag>();
    (*tag)["BlockId"] = StringTag{id.toString()};
    item.setUserData(std::move(tag));
}
std::optional<pack::ResourceId> readAttachmentId(ItemStackBase const& item) {
    auto identity=readItemIdentity(item);
    return identity && identity->kind==pack::ItemKind::Attachment ? std::optional(identity->id) : std::nullopt;
}
void writeAttachmentId(ItemStack& item,pack::ResourceId const& id) {
    auto tag=item.mUserData ? item.mUserData->clone() : std::make_unique<CompoundTag>();
    (*tag)["AttachmentId"]=StringTag{id.toString()}; item.setUserData(std::move(tag));
}
void applyDefaultBuiltInAttachments(CompoundTag& root, pack::GunPackRegistry const& packs, pack::GunData const& gun) {
    for (size_t i = 0; i < gun.builtInAttachments.size(); ++i) {
        auto const& spec = gun.builtInAttachments[i];
        if (!spec || !spec->defaultAttachment) continue;
        std::string const key = "Attachment" + std::string(gun::AttachmentTypes[i].constant);
        if (root.contains(key, Tag::Compound)) continue;
        if (!packs.attachment(*spec->defaultAttachment)) continue;

        ItemStack attStack;
        attStack.reinit(std::string(pack::itemType(pack::ItemKind::Attachment)), 1, 0);
        if (attStack.isNull()) continue;
        auto attTag = std::make_unique<CompoundTag>();
        (*attTag)["AttachmentId"]         = StringTag{spec->defaultAttachment->toString()};
        (*attTag)["VirtualOemAttachment"] = ByteTag{1};
        attStack.setUserData(std::move(attTag));
        if (auto saved = attStack.save(SaveContext{})) {
            (*saved)["id"]    = StringTag{std::string(pack::itemType(pack::ItemKind::Attachment))};
            (*saved)["Count"] = ByteTag{1};
            root[key]         = *saved;
        }
    }
}
bool giveGun(Player& player,pack::ResourceId const& id) {
    auto const& packs=TaczMod::getInstance().gunPacks();
    auto gun=packs.gun(id); if (!gun) return false;
    ItemStack stack;
    stack.reinit(std::string(pack::itemType(pack::ItemKind::Gun)),1,0);
    if (stack.isNull()) return false; // missing BP: never silently substitute vanilla
    auto values=pack::itemUserData({pack::ItemKind::Gun,id},&gun->data);
    auto tag=std::make_unique<CompoundTag>();
    for (auto it=values.begin();it!=values.end();++it) {
        if (it->is_boolean()) (*tag)[it.key()]=ByteTag{it->get<bool>() ? 1 : 0};
        else if (it->is_number_integer()) (*tag)[it.key()]=IntTag{it->get<int>()};
        else if (it->is_number_float()) (*tag)[it.key()]=FloatTag{it->get<float>()};
        else (*tag)[it.key()]=StringTag{it->get<std::string>()};
    }
    applyDefaultBuiltInAttachments(*tag,packs,gun->data);
    // No language-fixed display.Name: clients resolve the pack name at hover time.
    stack.setUserData(std::move(tag));
    auto& inventory=player.getInventory();
    std::vector<ItemStack> before;
    for (int slot=0;slot<inventory.getContainerSize();++slot) before.emplace_back(inventory.getItem(slot));
    // Native insertion, without addAndRefresh's unrelated full-container resend.
    bool added;
    { debug::invwatch::ModWriteScope modWrite{"give-gun/new-instance",-1,&inventory};
      added=inventory.add(stack); }
    for (int slot=0;slot<int(before.size());++slot) if (before[slot].isNull() && !inventory.getItem(slot).isNull())
        sendTrackedInventorySlot(player,slot,0,"give-gun/native-add");
    return added || stack.isNull() || player.drop(stack,false); // one gun: no partial insertion
}
bool giveAttachment(Player& player,pack::ResourceId const& id) {
    if (!TaczMod::getInstance().gunPacks().attachment(id)) return false;
    ItemStack stack;
    stack.reinit(std::string(pack::itemType(pack::ItemKind::Attachment)),1,0);
    if (stack.isNull()) return false;
    writeAttachmentId(stack,id);
    auto& inventory=player.getInventory();
    std::vector<ItemStack> before;
    for (int slot=0;slot<inventory.getContainerSize();++slot) before.emplace_back(inventory.getItem(slot));
    bool added;
    { debug::invwatch::ModWriteScope modWrite{"give-attachment/new-instance",-1,&inventory};
      added=inventory.add(stack); }
    for (int slot=0;slot<int(before.size());++slot) if (before[slot].isNull() && !inventory.getItem(slot).isNull())
        sendTrackedInventorySlot(player,slot,0,"give-attachment/native-add");
    return added || stack.isNull() || player.drop(stack,false);
}
namespace {
#ifdef TACZ_CLIENT
static_assert(std::is_same_v<decltype(&ItemStackBase::getHoverName),std::string (ItemStackBase::*)() const>);
#endif
#ifdef TACZ_CLIENT
std::string currentLanguage() {
    return getI18n().getCurrentLanguage()->getFullLanguageCode(); // SDK returns not_null
}
std::string realCustomName(ItemStackBase const& stack) {
    auto name=stack.getCustomName();
    if (!name.empty() && stack.mUserData && stack.mUserData->contains("TaczAutoName",Tag::String)
        && name==static_cast<std::string const&>((*stack.mUserData)["TaczAutoName"])) return {};
    return name;
}
std::optional<std::string> customBloodStrikeKey(ItemStackBase const& stack, pack::GunPackRegistry const& packs, std::string const& custom) {
    if (!stack.mUserData || !stack.mUserData->contains("EntityTag", Tag::Compound)) return std::nullopt;
    auto const& entityTag = (*stack.mUserData)["EntityTag"].get<CompoundTag>();
    if (!entityTag.contains("variant", Tag::String)) return std::nullopt;
    std::string const& variant = static_cast<std::string const&>(entityTag["variant"]);
    if (variant != "tacz:blood_strike_1") return std::nullopt;
    std::string const key = "item.tacz.painting.blood_strike_1";
    if (!custom.empty() && custom != packs.localize(key, "en_us") && custom != packs.localize(key, "zh_cn")) {
        return std::nullopt; // Preserve manual anvil renames.
    }
    return key;
}
struct ResolvedName {
    std::string text;
    bool        preserveFormatting = false;
};
std::optional<ResolvedName> resolvedName(ItemStackBase const& stack) {
    if (!client::shooter::worldToken()) return std::nullopt;
    auto const& packs  = TaczMod::getInstance().gunPacks();
    auto        custom = realCustomName(stack);
    auto        locale = currentLanguage();
    if (auto identity = readItemIdentity(stack)) {
        auto name = custom.empty() ? pack::itemName(packs, *identity, locale) : custom;
        static std::atomic<int> samples = 0;
        if (samples.fetch_add(1) < 12) TaczMod::getInstance().getSelf().getLogger().info(
            "[pack-items] name id={} language={} text={}", identity->id.toString(), locale, name);
        return ResolvedName{std::move(name), false};
    }
    if (auto blockId = resolvedBlockId(stack)) {
        if (!custom.empty()) return ResolvedName{std::move(custom), true};
        if (auto const* block = packs.block(*blockId); block && !block->index.name.empty()) {
            return ResolvedName{pack::lookupTranslation(packs.languages(), block->index.name, locale), true};
        }
        return std::nullopt;
    }
    if (auto key = customBloodStrikeKey(stack, packs, custom)) {
        return ResolvedName{pack::lookupTranslation(packs.languages(), *key, locale), true};
    }
    if (auto box = readAmmoBox(stack)) {
        std::string_view color   = "§f";
        std::string_view nameKey = "item.tacz.ammo_box.iron";
        if (box->allTypeCreative) {
            color   = "§5";
            nameKey = "item.tacz.ammo_box.all_type_creative";
        } else if (box->creative) {
            color   = "§5";
            nameKey = "item.tacz.ammo_box.creative";
        } else if (box->level == model::ammobox::GoldLevel) {
            color   = "§e";
            nameKey = "item.tacz.ammo_box.gold";
        } else if (box->level == model::ammobox::DiamondLevel) {
            color   = "§b";
            nameKey = "item.tacz.ammo_box.diamond";
        }
        std::string title = custom.empty() ? pack::lookupTranslation(packs.languages(), std::string(nameKey), locale)
                                           : std::move(custom);
        return ResolvedName{std::string(color) + std::move(title), true};
    }
    std::string const typeName = stack.getTypeName();
    if (typeName == "tacz:target_minecart") {
        if (!custom.empty()) return ResolvedName{std::move(custom), true};
        return ResolvedName{pack::lookupTranslation(packs.languages(), "item.tacz.target_minecart", locale), true};
    }
    if (auto prefix = pack::customBlockTitlePrefix(typeName)) {
        if (!custom.empty()) return ResolvedName{std::string(*prefix) + std::move(custom), true};
        if (auto key = pack::customBlockNameKey(typeName)) {
            return ResolvedName{std::string(*prefix) + pack::lookupTranslation(packs.languages(), std::string(*key), locale), true};
        }
    }
    return std::nullopt;
}
std::string formatResolvedName(ResolvedName const& resolved) {
    if (resolved.preserveFormatting) {
        if (resolved.text.starts_with("§")) return "§r" + resolved.text + "§r";
        return "§r§f" + resolved.text + "§r";
    }
    return "§r§f" + pack::stripFormatting(resolved.text);
}
LL_TYPE_INSTANCE_HOOK(PackHoverName,ll::memory::HookPriority::Normal,ItemStackBase,&ItemStackBase::getHoverName,std::string) {
    auto name=resolvedName(*this); return name ? formatResolvedName(*name) : origin();
}
using Redacted=Bedrock::Safety::RedactableString;
static_assert(std::is_convertible_v<IntTag,int> && !std::is_convertible_v<IntTag,double>);
static_assert(std::is_convertible_v<ByteTag,int> && !std::is_convertible_v<ByteTag,double>);
static_assert(std::is_same_v<decltype(&ItemStackBase::getName),std::string (ItemStackBase::*)() const>);
static_assert(std::is_same_v<decltype(&ItemStackBase::getRedactedHoverName),Redacted (ItemStackBase::*)() const>);
static_assert(std::is_same_v<decltype(&ItemStackBase::getRedactedName),Redacted (ItemStackBase::*)() const>);
static_assert(std::is_same_v<decltype(&ItemStackBase::getFormattedHovertext),Redacted (ItemStackBase::*)(Level&,bool) const>);
static_assert(std::is_same_v<decltype(&Localization::getFullLanguageCode),std::string (Localization::*)() const>);
LL_TYPE_INSTANCE_HOOK(PackName,ll::memory::HookPriority::Normal,ItemStackBase,&ItemStackBase::getName,std::string) {
    auto name=resolvedName(*this); return name ? formatResolvedName(*name) : origin();
}
LL_TYPE_INSTANCE_HOOK(PackRedactedHover,ll::memory::HookPriority::Normal,ItemStackBase,&ItemStackBase::getRedactedHoverName,Redacted) {
    auto name=resolvedName(*this); return name ? Redacted(formatResolvedName(*name)) : origin();
}
LL_TYPE_INSTANCE_HOOK(PackRedactedName,ll::memory::HookPriority::Normal,ItemStackBase,&ItemStackBase::getRedactedName,Redacted) {
    auto name=resolvedName(*this); return name ? Redacted(formatResolvedName(*name)) : origin();
}
struct MemoizedAttachmentTooltip {
    pack::AttachmentRichTooltip attachment;
    pack::AttachmentTooltipVariants variants;
    size_t collapsedLines=0;
    size_t expandedLines=0;
};
std::mutex attachmentMemoMutex;
uint64_t attachmentMemoGeneration=0;
std::map<std::pair<std::string,pack::ResourceId>,MemoizedAttachmentTooltip> attachmentMemo;
constexpr size_t AttachmentMemoLimit=4096;
void clearAttachmentMemo() {
    std::lock_guard lock(attachmentMemoMutex);
    attachmentMemo.clear();
    attachmentMemoGeneration=0;
}
LL_TYPE_INSTANCE_HOOK(PackTooltip,ll::memory::HookPriority::Normal,ItemStackBase,&ItemStackBase::getFormattedHovertext,Redacted,Level& level,bool category) {
    if (!client::shooter::worldToken()) return origin(level,category);
    auto identity=readItemIdentity(*this);
    if (!identity) {
        auto blockId = resolvedBlockId(*this);
        if (!blockId) {
            auto const& packs = TaczMod::getInstance().gunPacks();
            if (auto key = customBloodStrikeKey(*this, packs, realCustomName(*this))) {
                auto const customLore = getCustomLore();
                std::string text = "§r" + pack::lookupTranslation(packs.languages(), *key, currentLanguage()) + "§r";
                pack::RichTooltip rich;
                rich.lines.push_back(pack::TooltipLine{text, 0.f, 0.f});
                for (size_t i = 0; i < customLore.size(); ++i) {
                    std::string loreLine = "§r§7" + customLore[i] + "§r";
                    text += "\n" + loreLine;
                    rich.lines.push_back(pack::TooltipLine{std::move(loreLine), i == 0 ? 2.f : 0.f, 0.f});
                }
                if (!customLore.empty()) {
                    client::hud::rememberRichTooltip(text, std::move(rich));
                }
                return Redacted(text);
            }
            if (auto box = readAmmoBox(*this)) {
                auto const                lore = getCustomLore();
                pack::AmmoBoxTooltipInput input;
                input.level                = box->level;
                input.creative             = box->creative;
                input.allTypeCreative      = box->allTypeCreative;
                if (!model::ammobox::isEmptyAmmoId(box->ammoId)) {
                    input.ammoId = pack::ResourceId::parse(box->ammoId);
                }
                input.ammoCount            = box->ammoCount;
                input.color                = box->color;
                input.customName           = realCustomName(*this);
                input.lore                 = lore;
                input.showAdvancedColorHex = client::hitboxdebug::lamiumItemDetailsEnabled();
                auto res                   = pack::buildAmmoBoxTooltip(packs, currentLanguage(), input);
                if (res.ammoIcon) {
                    client::hud::rememberTooltip(res.text, *res.ammoIcon);
                }
                client::hud::rememberRichTooltip(res.text, std::move(res.rich));
                return Redacted(res.text);
            }
            std::string const typeName = getTypeName();
            if (pack::customBlockTitlePrefix(typeName)) {
                auto const lore = getCustomLore();
                pack::CustomBlockTooltipInput input;
                input.customName           = realCustomName(*this);
                input.lore                 = lore;
                input.showAdvancedColorHex = client::hitboxdebug::lamiumItemDetailsEnabled();
                if (mUserData) {
                    if (mUserData->contains("TaczPegboardColor", Tag::Int)) {
                        input.pegboardColor = pack::tooltipTagInteger((*mUserData)["TaczPegboardColor"].get<IntTag>());
                    }
                    if (mUserData->contains("TaczAmmoStorage", Tag::String)) {
                        input.ammoStorageJson = static_cast<std::string const&>((*mUserData)["TaczAmmoStorage"]);
                    }
                }
                if (auto res = pack::buildCustomBlockTooltip(packs, typeName, currentLanguage(), input)) {
                    if (!res->ammoIcons.empty()) {
                        client::hud::rememberTooltipIcons(res->text, std::move(res->ammoIcons));
                    }
                    client::hud::rememberRichTooltip(res->text, std::move(res->rich));
                    return Redacted(res->text);
                }
            }
            return origin(level,category);
        }
        try {
            auto const& packs = TaczMod::getInstance().gunPacks();
            auto const* block = packs.block(*blockId);
            if (!block) return origin(level, category);
            auto const locale     = currentLanguage();
            auto const customName = realCustomName(*this);
            auto const lore       = getCustomLore();
            auto rich             = pack::buildPackBlockRichTooltip(packs, *blockId, locale, customName, lore);
            std::string text      = pack::packBlockTooltipText(rich);
            client::hud::rememberRichTooltip(text, std::move(rich));
            return Redacted(text);
        } catch (...) {
            return origin(level, category);
        }
    }
    try {
        auto locale=currentLanguage();
        pack::TooltipState state;
        state.attachmentShift=client::shooter::tooltipShiftHeld();
        {
            auto const srvCfg = config::activeServerConfig();
            auto const cliCfg = config::clientConfig();
            state.damageMultiplier      = srvCfg.damageBaseMultiplier;
            state.armorIgnoreMultiplier = srvCfg.armorIgnoreBaseMultiplier;
            state.headShotMultiplier    = srvCfg.headShotBaseMultiplier;
            state.weightSpeedMultiplier = srvCfg.weightSpeedMultiplier;
            state.refitKey              = cliCfg.refitKey;
        }
        client::hud::traceTooltipGeneration(identity->id.toString(),state.attachmentShift);
        if (mUserData) {
            auto number=[&](std::string_view key,int fallback=0) {
                if (!mUserData->contains(key)) return fallback;
                auto const& value=(*mUserData)[key];
                switch(value.index()) {
                case Tag::Byte: return pack::tooltipTagInteger(value.get<ByteTag>());
                case Tag::Short: return pack::tooltipTagInteger(value.get<ShortTag>());
                case Tag::Int: return pack::tooltipTagInteger(value.get<IntTag>());
                case Tag::Int64: return pack::tooltipTagInteger(value.get<Int64Tag>());
                case Tag::Float: return pack::tooltipTagInteger(value.get<FloatTag>());
                case Tag::Double: return pack::tooltipTagInteger(value.get<DoubleTag>());
                default: return fallback;
                }
            };
            state.ammo=number("GunCurrentAmmoCount"); state.chamber=number("HasBulletInBarrel")!=0;
            state.hideFlags=static_cast<unsigned>(number("HideFlags")); // Java item default=0, any numeric tag
            if (identity->kind==pack::ItemKind::Attachment && mUserData->contains("LaserColor",Tag::Int)) state.laserColor=number("LaserColor");
            if (mUserData->contains("DummyAmmo",Tag::Int)) state.dummy=number("DummyAmmo");
            if (mUserData->contains("GunFireMode",Tag::String)) {
                std::string mode=static_cast<std::string const&>((*mUserData)["GunFireMode"]);
                if (mode=="AUTO") state.mode=pack::FireMode::Auto;
                if (mode=="SEMI") state.mode=pack::FireMode::Semi;
                if (mode=="BURST") state.mode=pack::FireMode::Burst;
            }
        }
        auto const& packs=TaczMod::getInstance().gunPacks();
        if (identity->kind == pack::ItemKind::Gun) {
            if (auto gunState = nbt::readGun(*this)) {
                if (auto const* gunEntry = packs.gun(identity->id)) {
                    state.capacity = nbt::maxAmmoCount(*gunState, gunEntry->data);
                }
            }
        }
        auto const customName=realCustomName(*this);
        auto const lore=getCustomLore();
        std::string text;
        size_t lineCount=0;
        if (identity->kind==pack::ItemKind::Attachment) {
            pack::AttachmentRichTooltip attachment;
            pack::AttachmentTooltipVariants variants;
            bool const cacheable=customName.empty() && lore.empty() && !state.laserColor;
            auto const packGeneration=packs.generation();
            if (cacheable) {
                std::lock_guard lock(attachmentMemoMutex);
                if (attachmentMemoGeneration!=packGeneration) {
                    attachmentMemo.clear();
                    attachmentMemoGeneration=packGeneration;
                }
                if (auto it=attachmentMemo.find({locale,identity->id});it!=attachmentMemo.end()) {
                    attachment=it->second.attachment;
                    variants=it->second.variants;
                    lineCount=state.attachmentShift ? it->second.expandedLines : it->second.collapsedLines;
                }
            }
            if (attachment.upperLines.empty()) {
                attachment=pack::buildAttachmentTooltip(packs,identity->id,locale,state,customName,lore,false);
                attachment.upperLines.front()+=pack::tooltipIdentityMarker(identity->id.toString());
                pack::ItemTooltip const collapsed{attachment.textLines(false),std::nullopt};
                pack::ItemTooltip const expanded{attachment.textLines(true),std::nullopt};
                variants={collapsed.text(),expanded.text()};
                lineCount=(state.attachmentShift ? expanded : collapsed).lines.size();
                if (cacheable) {
                    std::lock_guard lock(attachmentMemoMutex);
                    if (attachmentMemoGeneration!=packGeneration) {
                        attachmentMemo.clear();
                        attachmentMemoGeneration=packGeneration;
                    }
                    if (attachmentMemo.size()>=AttachmentMemoLimit) attachmentMemo.clear();
                    attachmentMemo.insert_or_assign(std::pair{locale,identity->id},
                        MemoizedAttachmentTooltip{attachment,variants,collapsed.lines.size(),expanded.lines.size()});
                }
            }
            if (config::clientConfig().enableTaczIdInTooltip && client::hitboxdebug::lamiumItemDetailsEnabled()) {
                std::string const idLine = "§r§8" + identity->id.toString() + "§r";
                attachment.lowerLines.push_back(idLine);
                variants.collapsed += "\n" + idLine;
                variants.expanded += "\n" + idLine;
            }
            text=variants.select(state.attachmentShift);
            client::hud::rememberAttachmentTooltip(std::move(variants),std::move(attachment));
        } else {
            auto tooltip=pack::buildItemTooltip(packs,*identity,locale,state,customName);
            for (size_t i=0;i<lore.size();++i) {
                std::string loreLine="§r§7"+lore[i]+"§r";
                tooltip.lines.push_back(loreLine);
                tooltip.rich.lines.push_back(pack::TooltipLine{std::move(loreLine), i==0 ? 4.f : 0.f, 0.f});
            }
            if (config::clientConfig().enableTaczIdInTooltip && client::hitboxdebug::lamiumItemDetailsEnabled()) {
                std::string idLine = "§r§8" + identity->id.toString() + "§r";
                tooltip.lines.push_back(idLine);
                tooltip.rich.lines.push_back(pack::TooltipLine{std::move(idLine), 2.f, 0.f});
            }
            text=tooltip.text();
            lineCount=tooltip.lines.size();
            if (tooltip.ammoIcon) client::hud::rememberTooltip(text,*tooltip.ammoIcon);
            client::hud::rememberRichTooltip(text,std::move(tooltip.rich));
        }
        client::hud::rememberTooltipStyleItem(text,identity->kind);
        static std::atomic<int> samples=0;
        if (samples.fetch_add(1)<12) TaczMod::getInstance().getSelf().getLogger().info(
            "[pack-items] hover id={} language={} lines={} ammo={} chamber={} ammoTagPresent={} chamberTagPresent={} hideFlags={}",
            identity->id.toString(),locale,lineCount,state.ammo,state.chamber,
            mUserData && mUserData->contains("GunCurrentAmmoCount"),mUserData && mUserData->contains("HasBulletInBarrel"),state.hideFlags);
        return Redacted(text);
    } catch (std::exception const& e) {
        static std::atomic<bool> warned=false;
        if (!warned.exchange(true)) TaczMod::getInstance().getSelf().getLogger().warn("[pack-items] tooltip fallback: {}",e.what());
        return origin(level,category);
    }
}
#endif
bool nameHook=false,plainNameHook=false,redactedHoverHook=false,redactedNameHook=false,tooltipHook=false;
}
void enablePackItems() {
    enableAmmoInventory();
#ifdef TACZ_CLIENT
    nameHook=PackHoverName::hook()==0;
    plainNameHook=PackName::hook()==0;
    redactedHoverHook=PackRedactedHover::hook()==0;
    redactedNameHook=PackRedactedName::hook()==0;
    tooltipHook=PackTooltip::hook()==0;
#endif
    auto& mod=TaczMod::getInstance();
    mod.getSelf().getLogger().info("[pack-items] stackLimit=descriptor-bridge hoverName={} name={} redactedHover={} redactedName={} tooltip={}",nameHook,plainNameHook,redactedHoverHook,redactedNameHook,tooltipHook);
    for (auto const& [id,ammo]:mod.gunPacks().ammos()) if (ammo.index.stackSize>64)
        mod.getSelf().getLogger().warn("[pack-items] {} stack_size={} exceeds Bedrock1..64; using64",id.toString(),ammo.index.stackSize);
}
void disablePackItems() {
    disableAmmoInventory();
#ifdef TACZ_CLIENT
    clearAttachmentMemo();
    if (nameHook) PackHoverName::unhook();
    if (plainNameHook) PackName::unhook();
    if (redactedHoverHook) PackRedactedHover::unhook();
    if (redactedNameHook) PackRedactedName::unhook();
    if (tooltipHook) PackTooltip::unhook();
#endif
    nameHook=plainNameHook=redactedHoverHook=redactedNameHook=tooltipHook=false;
}
void onPackReload() {
    clearStackLimitBridge();
#ifdef TACZ_CLIENT
    clearAttachmentMemo();
#endif
    auto& mod = TaczMod::getInstance();
    for (auto const& [id, ammo] : mod.gunPacks().ammos()) if (ammo.index.stackSize > 64)
        mod.getSelf().getLogger().warn("[pack-items] {} stack_size={} exceeds Bedrock1..64; using64", id.toString(), ammo.index.stackSize);
}
}
