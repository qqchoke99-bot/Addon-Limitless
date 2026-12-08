#include "client/ui/RefitScreen.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <vector>
#include "ll/api/event/EventBus.h"
#include "ll/api/event/client/ClientExitLevelEvent.h"
#include "ll/api/event/input/KeyInputEvent.h"
#include "ll/api/event/input/MouseInputEvent.h"
#include "ll/api/event/render/UIRenderEvent.h"
#include "ll/api/service/TargetedBedrock.h"
#include "ll/api/thread/ClientThreadExecutor.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/game/IMinecraftGame.h"
#include "mc/client/gui/CaretMeasureData.h"
#include "mc/client/gui/Font.h"
#include "mc/client/gui/FontHandle.h"
#include "mc/client/gui/FontRepository.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/gui/TextMeasureData.h"
#include "mc/client/gui/screens/ScreenView.h"
#include "mc/client/gui/screens/UIScene.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/input/HIDController.h"
#include "mc/deps/input/MouseAction.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/locale/I18n.h"
#include "mc/locale/Localization.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/item/ItemStack.h"
#include "client/gameplay/ClientShooter.h"
#include "client/ui/GunDiagram.h"
#include "client/ui/GunHud.h"
#include "client/ui/ModalScene.h"
#include "client/ui/RefitButtons.h"
#include "client/ui/RefitSounds.h"
#include "config/RuntimeConfig.h"
#include "gun/UnloadKey.h"
#include <Windows.h>
#include "client/ui/UiImages.h"
#include "gun/AttachmentCommand.h"
#include "gun/AttachmentInstall.h"
#include "gun/AttachmentVariants.h"
#include "gun/RefitProtocol.h"
#include "gun/SlotAdapters.h"
#include "model/RefitScreenModel.h"
#include "model/RefitView.h"
#include "mod/TaczMod.h"
#include "nbt/GunItem.h"
#include "nbt/PackItem.h"
#include "net/RefitPackets.h"
#include "pack/BuiltInAttachments.h"
#include "pack/ItemTooltip.h"
#include "pack/PackItems.h"

namespace tacz::client::refit {
namespace {
using Clock = std::chrono::steady_clock;
namespace mdl = tacz::model::refit;
namespace proto = tacz::gun::refit;
using mdl::Rect;

auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

struct Click { float x, y; };

constexpr float TextHeight = 8;
const std::string SlotTexture = "assets/tacz/textures/gui/refit_slot.png";
const std::string IconsTexture = "assets/tacz/textures/gui/refit_slot_icons.png";
const std::string UnloadTexture = "assets/tacz/textures/gui/refit_unload.png";
const std::string TurnPageTexture = "assets/tacz/textures/gui/refit_turn_page.png";
constexpr auto MessageDuration = std::chrono::seconds(4);
constexpr auto PendingTimeout = std::chrono::milliseconds(mdl::PendingTimeoutMs);
constexpr size_t InboxLimit = 16;

std::recursive_mutex mutex;
IClientInstance* client = nullptr;
LocalPlayer* openedPlayer = nullptr;
std::shared_ptr<AbstractScene> scene;
float inverseScale = 0;
bool closing = false;
std::optional<Click> pendingClick;
bool leftDown = false; // the left button is held after a press we took (slider drag)
bool releaseOverSlider = false; // the left button went up over a slider; the render pass plays its click
bool pendingEscape = false;
std::string autoReason;
int openedSlot = -1;
pack::ResourceId openedGun;

int selected = -1;
int viewWanted = model::refitview::None;
int page = 0;
proto::Pending pending;
uint64_t sequence = 0;
Clock::time_point pendingAt;
std::string message;
Clock::time_point messageUntil;

struct InventoryCache {
    std::string signature;
    std::vector<mdl::InventoryEntry> all;
} cache;

std::mutex inboxMutex;
std::vector<proto::Result> inbox;
std::atomic<bool> accepting{false};

Clock::time_point renderWindow = Clock::now();
int renderSeen = 0, renderOurs = 0, renderDrawn = 0;
bool renderDrawAll = false;
constexpr int RenderFallbackMinCalls = 30;

struct Stats {
    int opens = 0, closes = 0, installs = 0, unloads = 0, timeouts = 0;
    int results[5] = {};
    std::string lastExit = "none";
} stats;

ll::event::ListenerPtr listeners[4];

bool ownsTop() {
    return client && scene && modal::isTop(*client, scene.get());
}

void clearInbox() {
    std::lock_guard lock(inboxMutex);
    inbox.clear();
}

void clearState() {
    model::refitview::controller().setOpen(false);
    viewWanted = model::refitview::None;
    accepting = false;
    scene.reset();
    client = nullptr;
    openedPlayer = nullptr;
    pendingClick.reset();
    leftDown = false;
    releaseOverSlider = false;
    buttons::reset();
    pendingEscape = false;
    closing = false;
    autoReason.clear();
    selected = -1;
    page = 0;
    pending.reset();
    message.clear();
    cache = {};
    clearInbox();
}

void fill(MinecraftUIRenderContext& context, Rect r, mce::Color color, float alpha) {
    if (r.w <= 0 || r.h <= 0) return;
    context.fillRectangle(RectangleArea{r.x, r.x + r.w, r.y, r.y + r.h}, color, alpha);
}

std::shared_ptr<Font> bitmapFont(FontRepository const& repo) {
    auto const& originals = repo.mOriginalMinecraftFonts.get();
    if (auto it = originals.find(repo.mDefaultFontId); it != originals.end() && it->second) return it->second;
    return repo.mFontHandle->mDefaultFont;
}

void text(MinecraftUIRenderContext& context, Font& font, float x, float y, std::string value, mce::Color color) {
    TextMeasureData const measure{1.f, 0, true, false, false, ::ui::TextAlignment::Left};
    CaretMeasureData const caret{-1, false};
    context.drawText(font, RectangleArea{x, x + 260, y, y + 10}, std::move(value), color, 1, ::ui::TextAlignment::Left, measure, caret);
}

std::string currentLocale() { return getI18n().getCurrentLanguage()->getFullLanguageCode(); }

std::string tr(std::string const& key, std::string const& locale) {
    return TaczMod::getInstance().gunPacks().localize(key, locale);
}

std::string slotLabel(int index, std::string const& locale) {
    return tr("tooltip.tacz.attachment." + std::string(gun::AttachmentTypes[static_cast<size_t>(index)].serialized), locale);
}

pack::AttachmentRichTooltip const& attachmentTooltipLines(std::string const& id, std::string const& locale,
    std::optional<int> laserColor, std::vector<std::string> const& lore, bool builtinSuffix) {
    static std::string cachedId, cachedLocale;
    static uint64_t cachedGeneration = 0;
    static std::optional<int> cachedLaser;
    static std::vector<std::string> cachedLore;
    static bool cachedBuiltinSuffix = false;
    static pack::AttachmentRichTooltip tooltip;
    auto const& packs = TaczMod::getInstance().gunPacks();
    if (cachedId == id && cachedLocale == locale && cachedGeneration == packs.generation()
        && cachedLaser == laserColor && cachedLore == lore && cachedBuiltinSuffix == builtinSuffix) return tooltip;
    pack::AttachmentRichTooltip next;
    if (auto parsed = pack::ResourceId::parse(id)) {
        pack::TooltipState state;
        state.laserColor = laserColor;
        next = pack::buildAttachmentTooltip(packs, *parsed, locale, state, {}, lore);
    }
    if (next.upperLines.empty()) next.upperLines.push_back(id);
    if (builtinSuffix && !next.upperLines.empty()) {
        std::string suffix = tr("gui.tacz.refit.builtin_suffix", locale);
        auto& line = next.upperLines.front();
        if (line.size() >= 3 && line.compare(line.size() - 3, 3, "§r") == 0) {
            line.insert(line.size() - 3, suffix);
        } else {
            line += suffix;
        }
    }
    tooltip = std::move(next);
    cachedId = id;
    cachedLocale = locale;
    cachedGeneration = packs.generation();
    cachedLaser = laserColor;
    cachedLore = lore;
    cachedBuiltinSuffix = builtinSuffix;
    return tooltip;
}

void setMessage(std::string value) {
    message = std::move(value);
    messageUntil = Clock::now() + MessageDuration;
}

bool attachmentLocked(ItemStack const& stack) {
    return gun::hasAttachmentLock([&](std::vector<std::string> const& path, std::string const& key, int mode) {
        return nbt::readNbt(stack.mUserData.get(), path, key, mode);
    });
}

struct View {
    nbt::GunItemState state;
    pack::GunEntry const* entry = nullptr;
    std::array<bool, mdl::SlotCount> allowed{}, installed{}, installedVirtual{}, installedBuiltin{};
    std::array<std::string, mdl::SlotCount> installedName, installedIcon, installedId;
    std::string gunName;
    std::vector<mdl::InventoryEntry> list;
};

bool emptyAttachment(std::string const& id) { return id.empty() || id == gun::EmptyAttachment; }

void refreshInventory(Player& player, View const& view, std::string const& locale) {
    auto const& packs = TaczMod::getInstance().gunPacks();
    int gunSlot = player.getSelectedItemSlot();
    auto gunId = view.state.gunId.toString();
    auto const& gunTag = player.getSelectedItem().mUserData;
    gun::NbtReader read = [&](auto const& path, auto const& key, int mode) { return nbt::readNbt(gunTag.get(), path, key, mode); };
    struct Raw { int slot, count; pack::ResourceId id; };
    std::vector<Raw> raw;
    auto signature = gunId + "|" + locale + "|" + std::to_string(packs.generation()) + "|" + std::to_string(gunSlot);
    for (size_t slot = 0; slot < gun::RenderAttachmentSlots; ++slot) {
        auto adapter = gun::adapter::selectedFor(gunId, gun::AttachmentTypes[slot].constant, read, packs.ruleTags(), packs.adapterRules());
        signature += "|" + adapter.value_or("") + ":" + view.installedId[slot];
    }
    auto& inventory = player.getInventory();
    int size = std::min(inventory.getContainerSize(), proto::MaxInventorySlot + 1);
    for (int slot = 0; slot < size; ++slot) {
        if (slot == gunSlot) continue;
        auto const& stack = inventory.getItem(slot);
        auto id = nbt::readAttachmentId(stack);
        if (!id || stack.getTypeName() != pack::itemType(pack::ItemKind::Attachment)) continue;
        raw.push_back({slot, static_cast<int>(stack.mCount), *id});
        signature += "|" + std::to_string(slot) + ":" + std::to_string(stack.mCount) + ":" + id->toString();
    }
    if (signature == cache.signature) return;
    cache.signature = std::move(signature);
    cache.all.clear();
    auto adapterAllow = gun::adapter::makeAdapterAllow(read, packs.ruleTags(), packs.adapterRules());
    std::array<std::set<std::string>, gun::RenderAttachmentSlots> displayedBySlot;
    for (auto const& item : raw) {
        auto const* attachment = packs.attachment(item.id);
        if (!attachment) continue;
        auto type = gun::attachmentCommandType(attachment->index.type).value_or("");
        mdl::InventoryEntry entry;
        entry.slot = item.slot;
        entry.count = item.count;
        entry.isAttachment = !type.empty();
        entry.allowed = entry.isAttachment && gun::allowAttachment(gunId, item.id.toString(), type, packs.ruleTags(),
            &view.entry->data.allowAttachmentTypes, adapterAllow);
        entry.builtinOem = attachment->index.builtinAttachment;
        entry.type = std::move(type);
        entry.sort = attachment->index.sort;
        entry.id = item.id.toString();
        entry.name = pack::itemName(packs, pack::ItemIdentity{pack::ItemKind::Attachment, item.id}, locale);
        entry.icon = pack::itemIcon(packs, pack::ItemIdentity{pack::ItemKind::Attachment, item.id}).value_or("");
        if (entry.allowed) {
            if (auto idx = proto::typeIndex(entry.type)) {
                displayedBySlot[static_cast<size_t>(*idx)].insert(entry.id);
            }
        }
        cache.all.push_back(std::move(entry));
    }
    for (size_t slot = 0; slot < gun::RenderAttachmentSlots; ++slot) {
        auto const& spec = view.entry->data.builtInAttachments[slot];
        auto const typeConst = gun::AttachmentTypes[slot].constant;
        if (!spec || !gun::allowAttachmentType(&view.entry->data.allowAttachmentTypes, typeConst)) continue;
        std::set<std::string> seenVirtual;
        for (auto const& candId : spec->attachments) {
            std::string const candStr = candId.toString();
            if (!seenVirtual.insert(candStr).second) continue;
            if (candStr == view.installedId[slot] || displayedBySlot[slot].contains(candStr)) continue;
            if (!pack::shouldShowVirtualOemIcon(view.entry->data, candId, slot)) continue;
            auto const* attachment = packs.attachment(candId);
            if (!attachment) continue;
            auto type = gun::attachmentCommandType(attachment->index.type).value_or("");
            if (type != typeConst) continue;
            if (!gun::allowAttachment(gunId, candStr, type, packs.ruleTags(),
                    &view.entry->data.allowAttachmentTypes, adapterAllow)) {
                continue;
            }
            mdl::InventoryEntry entry;
            entry.slot = -1;
            entry.count = 1;
            entry.isAttachment = true;
            entry.type = std::move(type);
            entry.allowed = true;
            entry.sort = attachment->index.sort;
            entry.virtualOem = true;
            entry.builtinOem = attachment->index.builtinAttachment;
            entry.id = candStr;
            entry.name = pack::itemName(packs, pack::ItemIdentity{pack::ItemKind::Attachment, candId}, locale);
            entry.icon = pack::itemIcon(packs, pack::ItemIdentity{pack::ItemKind::Attachment, candId}).value_or("");
            cache.all.push_back(std::move(entry));
        }
    }
}

std::optional<View> readView(Player& player, std::string const& locale) {
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto state = nbt::readGun(player.getSelectedItem());
    if (!state) return std::nullopt;
    auto const* entry = packs.gun(state->gunId);
    if (!entry) return std::nullopt;
    View view;
    view.state = std::move(*state);
    view.entry = entry;
    view.gunName = pack::itemName(packs, pack::ItemIdentity{pack::ItemKind::Gun, view.state.gunId}, locale);
    auto const* root = player.getSelectedItem().mUserData.get();
    for (int i = 0; i < mdl::SlotCount; ++i) {
        auto const& id = view.state.attachments[static_cast<size_t>(i)];
        auto const typeConst = gun::AttachmentTypes[static_cast<size_t>(i)].constant;
        view.allowed[i] = gun::allowAttachmentType(&entry->data.allowAttachmentTypes, typeConst);
        view.installed[i] = view.allowed[i] && !emptyAttachment(id);
        if (!view.installed[i]) continue;
        view.installedId[static_cast<size_t>(i)] = id;
        if (root) {
            auto const key = "Attachment" + std::string(typeConst);
            if (root->contains(key, Tag::Compound)) {
                auto const& installed = (*root)[key].get<CompoundTag>();
                if (installed.contains("tag", Tag::Compound)) {
                    auto const& tag = installed["tag"].get<CompoundTag>();
                    view.installedVirtual[static_cast<size_t>(i)] = tag.contains("VirtualOemAttachment", Tag::Byte)
                        && static_cast<schar>(tag["VirtualOemAttachment"]) != 0;
                }
            }
        }
        auto parsed = pack::ResourceId::parse(id);
        auto const* attEntry = parsed ? packs.attachment(*parsed) : nullptr;
        view.installedBuiltin[static_cast<size_t>(i)] = attEntry && attEntry->index.builtinAttachment;
        view.installedName[static_cast<size_t>(i)] = parsed
            ? pack::itemName(packs, pack::ItemIdentity{pack::ItemKind::Attachment, *parsed}, locale) : id;
        if (parsed) view.installedIcon[static_cast<size_t>(i)] = pack::itemIcon(packs, pack::ItemIdentity{pack::ItemKind::Attachment, *parsed}).value_or("");
    }
    refreshInventory(player, view, locale);
    return view;
}

// One request in flight; `make` builds it from the next sequence number. True when the request was sent.
template <class Make>
bool dispatch(LocalPlayer& player, Make make, std::string const&) {
    if (pending.busy()) return false;
    if (!net::RefitRequestPacket::canSendToServer()) return false;
    if (player.mSentSelectedSlot != player.getSelectedItemSlot()) return false;
    proto::Request request = make(sequence + 1);
    if (!pending.expect(request)) return false;
    sequence = request.sequence;
    pendingAt = Clock::now();
    message.clear();
    if (request.kind == proto::Kind::Install || request.kind == proto::Kind::InstallVirtual) ++stats.installs;
    else if (request.kind == proto::Kind::Unload) ++stats.unloads;
    net::RefitRequestPacket{std::move(request)}.sendToServer();
    return true;
}

bool send(LocalPlayer& player, View const& view, proto::Kind kind, int arg, std::string const& locale) {
    return dispatch(player, [&](uint64_t next) { return proto::Request{kind, next, player.getSelectedItemSlot(), view.state.gunId.toString(), arg}; }, locale);
}

// Java InventoryAttachmentSlot unload: the sound plays only when the removed attachment has somewhere to go.
bool hasFreeSlot(Player& player) {
    auto& inventory = player.getInventory();
    int size = inventory.getContainerSize(), gunSlot = player.getSelectedItemSlot();
    for (int slot = 0; slot < size; ++slot) if (slot != gunSlot && inventory.getItem(slot).isNull()) return true;
    return false;
}

// Laser colour edits go out outside the one-in-flight slot: they are unacknowledged on the screen, the server
// re-checks them, and they leave before the next install, unload or choice so the order matches what was done.
void uploadColors(LocalPlayer* player, bool all) {
    auto uploads = buttons::takeUploads(all);
    if (uploads.empty() || !player || player != openedPlayer || !net::RefitRequestPacket::canSendToServer()) return;
    if (player->mSentSelectedSlot != openedSlot || player->getSelectedItemSlot() != openedSlot) return;
    for (auto const& upload : uploads) {
        auto request = proto::laserColorRequest(sequence + 1, openedSlot, openedGun.toString(), upload.type, upload.hue, upload.saturation);
        if (!proto::valid(request)) continue;
        sequence = request.sequence;
        net::RefitRequestPacket{std::move(request)}.sendToServer();
    }
}

void consumeResults(LocalPlayer&, std::string const& locale) {
    std::vector<proto::Result> results;
    { std::lock_guard lock(inboxMutex); results.swap(inbox); }
    for (auto const& result : results) {
        if (!pending.accept(result)) continue;
        ++stats.results[static_cast<size_t>(result.status)];
        switch (result.status) {
        case proto::Status::Success: break;
        case proto::Status::NoSpace: {
            auto text = tr("gui.tacz.gun_refit.unload.no_space", locale);
            setMessage(text);
            hud::showToast(text);
            break;
        }
        case proto::Status::Refused:
        case proto::Status::Stale:
        case proto::Status::Error: break;
        }
    }
    if (pending.busy() && Clock::now() - pendingAt > PendingTimeout) {
        pending.reset();
        ++stats.timeouts;
    }
}

bool image(MinecraftUIRenderContext& context, std::string const& path, Rect r, mdl::Sprite sprite = {}, float alpha = 1,
    mce::Color color = mce::Color{1.f, 1.f, 1.f, 1.f}) {
    if (r.w <= 0 || r.h <= 0) return false;
    return hud::drawUiImage(context, path, {r.x, r.y}, {r.w, r.h}, color, alpha, {sprite.u, sprite.v}, {sprite.du, sprite.dv});
}

std::string firstGlyph(std::string const& value) {
    if (value.empty()) return {};
    size_t end = 1;
    while (end < value.size() && (static_cast<unsigned char>(value[end]) & 0xC0) == 0x80) ++end;
    return value.substr(0, end);
}

void render(ll::event::UIRenderEvent& event) {
    auto& context = event.uiRenderContext();
    auto& view = event.screenView();
    glm::vec2 size = view.mSize;
    inverseScale = context.mClient.getGuiData()->mInvGuiScale;
    glm::vec2 pointer = view.mPointerLocationPrevious;
    auto layout = mdl::layout(size.x, size.y);
    float const diagramLimit = layout.slots[mdl::SlotCount - 1].x; // the property diagram must stay left of the slot row

    auto* player = client->getLocalPlayer();
    mdl::CloseInputs close;
    close.player = player && player == openedPlayer;
    if (close.player) {
        auto current = nbt::readGun(player->getSelectedItem());
        close.alive = player->isAlive() && !player->isDead();
        close.openedSlot = openedSlot;
        close.slot = player->getSelectedItemSlot();
        close.gun = current.has_value();
        close.sameGun = current && current->gunId == openedGun;
    }
    if (auto reason = mdl::closeReason(close); reason != mdl::CloseReason::None) {
        if (!closing) {
            closing = true;
            model::refitview::controller().setOpen(false);
            autoReason = mdl::closeReasonName(reason);
            pendingClick.reset();
            modal::scheduleClose(*client, scene.get());
        }
        return;
    }

    auto locale = currentLocale();
    consumeResults(*player, locale);
    auto data = readView(*player, locale);
    if (!data) return;
    if (selected >= mdl::SlotCount || (selected >= 0 && !data->allowed[static_cast<size_t>(selected)])) {
        selected = -1; page = 0; viewWanted = model::refitview::None;
    } else if (selected < 0) {
        selected = -1;
    }
    if (selected >= 0)
        data->list = mdl::installableList(cache.all, gun::AttachmentTypes[static_cast<size_t>(selected)].constant, player->getSelectedItemSlot());
    int total = static_cast<int>(data->list.size());
    page = mdl::clampPage(page, total);
    bool canSend = net::RefitRequestPacket::canSendToServer();
    bool enabled = canSend && !pending.busy() && !closing;

    auto refreshButtons = [&] {
        buttons::update(layout, size, {data->state, *data->entry, player->getSelectedItem(), data->installedId, selected,
            viewWanted == model::refitview::None}, locale);
    };
    refreshButtons();

    mdl::HitState state;
    state.allowed = data->allowed; state.installed = data->installed;
    state.selected = selected; state.page = page; state.total = total;
    bool pressedNow = false;
    if (auto click = std::exchange(pendingClick, std::nullopt); click && !closing) {
        pressedNow = true;
        // The variant, adapter and slider controls are drawn over everything else, so they take the press first.
        auto control = buttons::press(click->x, click->y, enabled);
        bool onDiagram = !control.consumed && diagram::click(size, diagramLimit, click->x, click->y);
        auto target = onDiagram || control.consumed ? mdl::Hit{} : mdl::hit(layout, state, click->x, click->y);
        // Java: every active Button clicks before its action (the diagram buttons click inside diagram::click).
        if (control.clicked) sounds::click();
        sounds::pressed(target.kind, !control.consumed && !onDiagram && mdl::slotAt(layout, click->x, click->y) >= 0);
        if (target.kind == mdl::HitKind::Slot || target.kind == mdl::HitKind::Unload || target.kind == mdl::HitKind::Entry)
            uploadColors(player, true); // the edited colour belongs to the attachment about to change
        if (control.kind == buttons::Action::Kind::SetVariant)
            dispatch(*player, [&](uint64_t next) { return proto::variantRequest(next, player->getSelectedItemSlot(), data->state.gunId.toString(), control.type, control.id); }, locale);
        else if (control.kind == buttons::Action::Kind::SetAdapter) {
            page = 0;
            dispatch(*player, [&](uint64_t next) { return proto::adapterRequest(next, player->getSelectedItemSlot(), data->state.gunId.toString(), control.type, control.id); }, locale);
        }
        switch (target.kind) {
        case mdl::HitKind::Slot: {
            bool slotAllowed = target.index >= 0 && target.index < mdl::SlotCount && data->allowed[static_cast<size_t>(target.index)];
            selected = mdl::nextSlotSelection(selected, target.index, slotAllowed);
            page = 0;
            viewWanted = selected >= 0 ? selected : model::refitview::None;
            break;
        }
        case mdl::HitKind::Unload:
            if (enabled && send(*player, *data, proto::Kind::Unload, target.index, locale)
                && model::refitsounds::uninstallPlays(data->installed[static_cast<size_t>(target.index)], hasFreeSlot(*player),
                    data->installedVirtual[static_cast<size_t>(target.index)]))
                sounds::attachment(data->installedId[static_cast<size_t>(target.index)], sounds::Refit::Uninstall);
            break;
        case mdl::HitKind::Entry: {
            auto const& item = data->list[static_cast<size_t>(mdl::pageBegin(page, total) + target.index)];
            // Java plays the install sound when the request leaves, before the server answers; a refusal does not undo it.
            if (enabled) {
                bool sent = item.virtualOem
                    ? dispatch(*player, [&](uint64_t next) {
                          return proto::installVirtualRequest(next, player->getSelectedItemSlot(),
                              data->state.gunId.toString(), selected, item.id);
                      }, locale)
                    : send(*player, *data, proto::Kind::Install, item.slot, locale);
                if (sent) sounds::attachment(item.id, sounds::Refit::Install);
            }
            break;
        }
        case mdl::HitKind::PageUp: --page; break;
        case mdl::HitKind::PageDown: ++page; break;
        case mdl::HitKind::None:
            if (!control.consumed && !onDiagram && mdl::slotAt(layout, click->x, click->y) >= 0) {
                if (selected >= 0) uploadColors(player, true);
                selected = -1; page = 0;
                viewWanted = model::refitview::None;
            }
            break;
        }
        if (selected >= 0)
            data->list = mdl::installableList(cache.all, gun::AttachmentTypes[static_cast<size_t>(selected)].constant, player->getSelectedItemSlot());
        else
            data->list.clear();
        total = static_cast<int>(data->list.size());
        page = mdl::clampPage(page, total);
        enabled = canSend && !pending.busy() && !closing;
        state.selected = selected; state.page = page; state.total = total;
        refreshButtons();
    }
    if (std::exchange(releaseOverSlider, false) && !closing) sounds::click(); // Java ForgeSlider.onRelease
    if (!leftDown || closing) buttons::release();
    else if (!pressedNow) buttons::drag(pointer.x); // the press frame already set the value from the click position
    if (!closing) uploadColors(player, false); // edits of a target that is not on screen any more
    if (!closing && model::refitview::controller().snapshot().to != viewWanted)
        model::refitview::controller().changeView(viewWanted); // refused until fully open; retried next frame
    bool const overControl = buttons::covers(pointer.x, pointer.y);
    auto hover = overControl ? mdl::Hit{} : mdl::hit(layout, state, pointer.x, pointer.y);
    int hoverSlot = overControl ? -1 : mdl::slotAt(layout, pointer.x, pointer.y);

    auto fontRepo = context.mClient.getMinecraftGame_DEPRECATED().getFontRepository();
    auto fontPtr = bitmapFont(*fontRepo);
    if (!fontPtr) return;
    auto& font = *fontPtr;
    auto measure = [&](std::string const& value) { return static_cast<float>(context.getLineLength(font, value, 1, false)); };
    auto fit = [&](std::string value, float width) { return mdl::fitText(std::move(value), width, measure); };

    mce::Color const White{1.f, 1.f, 1.f, 1.f}, Yellow{1.f, .85f, .3f, 1.f};
    mce::Color const Black{0.f, 0.f, 0.f, 1.f};
    float const k = layout.scale;
    float const dim = enabled ? 1.f : .5f;

    auto fallbackFill = [&](Rect r) {
        fill(context, r, mce::Color{.2f, .2f, .24f, 1.f}, .85f);
        context.flushImages(White, 1, HashedString{"ui_fillColor"});
    };
    auto typeIcon = [&](Rect slot, int cell, float alpha) { image(context, IconsTexture, mdl::slotTypeIconRect(slot, k), mdl::iconSprite(cell), alpha); };

    struct TextOp { float x, y; std::string value; mce::Color color; bool strip; };
    std::vector<TextOp> texts;
    enum class Align { Left, Center, Right };
    auto put = [&](float anchorX, float y, std::string value, mce::Color color, Align align, float maxWidth, bool strip = true) {
        value = fit(std::move(value), maxWidth);
        if (value.empty()) return;
        float w = measure(value);
        float x = align == Align::Center ? anchorX - w / 2 : align == Align::Right ? anchorX - w : anchorX;
        x = std::clamp(x, 2.f, std::max(2.f, size.x - w - 2));
        texts.push_back({std::floor(x), std::floor(y), std::move(value), color, strip});
    };
    auto glyph = [&](Rect slot, std::string const& name, float alpha) {
        auto letter = firstGlyph(name);
        if (letter.empty()) return;
        auto r = mdl::slotItemRect(slot, k);
        texts.push_back({std::floor(r.x + (r.w - measure(letter)) / 2), std::floor(r.y + (r.h - TextHeight) / 2), std::move(letter),
            mce::Color{1.f, 1.f, 1.f, alpha}, false});
    };

    auto diagramTip = diagram::draw(context, font, size, diagramLimit, pointer, {data->state, *data->entry, player->getSelectedItemSlot()}, locale);
    auto buttonTip = buttons::draw(context, font, pointer, enabled, locale);

    for (int i = 0; i < mdl::SlotCount; ++i) {
        auto const& slot = layout.slots[static_cast<size_t>(i)];
        bool allowed = data->allowed[static_cast<size_t>(i)], installed = data->installed[static_cast<size_t>(i)];
        bool full = hoverSlot == i || selected == i;
        if (!image(context, SlotTexture, mdl::slotFrameRect(slot, full, k), mdl::slotFrameSprite(full))) fallbackFill(slot);
        if (!installed) { typeIcon(slot, mdl::iconCell(i, allowed), 1.f); continue; }
        auto const& path = data->installedIcon[static_cast<size_t>(i)];
        if (path.empty() || !image(context, path, mdl::slotItemRect(slot, k))) {
            typeIcon(slot, mdl::iconCell(i, true), .45f);
            glyph(slot, data->installedName[static_cast<size_t>(i)], 1.f);
        }
    }
    if (selected >= 0 && data->installed[static_cast<size_t>(selected)]) {
        bool over = hover.kind == mdl::HitKind::Unload;
        if (!image(context, UnloadTexture, layout.unloadButtons[static_cast<size_t>(selected)], mdl::unloadSprite(over), dim))
            fallbackFill(layout.unloadButtons[static_cast<size_t>(selected)]);
    }

    int rows = mdl::pageSize(page, total);
    for (int i = 0; i < rows; ++i) {
        auto const& slot = layout.entries[static_cast<size_t>(i)];
        auto const& item = data->list[static_cast<size_t>(mdl::pageBegin(page, total) + i)];
        bool over = hover.kind == mdl::HitKind::Entry && hover.index == i;
        if (!image(context, SlotTexture, mdl::slotFrameRect(slot, over, k), mdl::slotFrameSprite(over), dim)) fallbackFill(slot);
        if (item.icon.empty() || !image(context, item.icon, mdl::slotItemRect(slot, k), {}, dim)) {
            typeIcon(slot, mdl::iconCell(selected, true), .45f * dim);
            glyph(slot, item.name, dim);
        }
    }
    if (mdl::pageCount(total) > 1) {
        bool up = page > 0, down = page + 1 < mdl::pageCount(total);
        bool overUp = hover.kind == mdl::HitKind::PageUp, overDown = hover.kind == mdl::HitKind::PageDown;
        if (up) image(context, TurnPageTexture, mdl::turnPageRect(layout.pageUp, overUp, k), mdl::turnPageSprite(true, overUp));
        if (down) image(context, TurnPageTexture, mdl::turnPageRect(layout.pageDown, overDown, k), mdl::turnPageSprite(false, overDown));
    }

    if (hoverSlot >= 0) {
        bool loaded = hoverSlot == selected && data->installed[static_cast<size_t>(hoverSlot)];
        auto anchor = mdl::labelAnchor(layout, hoverSlot, loaded);
        put(anchor.x, anchor.y, slotLabel(hoverSlot, locale), White, Align::Center, size.x - 8, false); // Java: plain shadowed text, no backing
    }
    if (!message.empty() && Clock::now() < messageUntil) put(layout.message.x + layout.message.w / 2, layout.message.y, message, Yellow, Align::Center, size.x - 8);

    for (auto const& op : texts)
        if (op.strip) fill(context, {op.x - 2, op.y - 1, measure(op.value) + 4, TextHeight + 2}, Black, .5f);
    context.flushImages(White, 1, HashedString{"ui_fillColor"});
    for (auto& op : texts) text(context, font, op.x, op.y, std::move(op.value), op.color);
    context.flushText(0, std::nullopt);

    // Attachment hovers share the inventory tooltip content and Shift behavior.
    std::vector<std::string> tip;
    std::string attachmentId;
    std::optional<int> tipLaserColor;
    std::vector<std::string> tipLore;
    bool tipBuiltin = false;
    if (hover.kind == mdl::HitKind::Unload) tip.push_back(tr("tooltip.tacz.refit.unload", locale));
    else if (hover.kind == mdl::HitKind::Entry) {
        auto const& entry = data->list[static_cast<size_t>(mdl::pageBegin(page, total) + hover.index)];
        attachmentId = entry.id;
        tipBuiltin = entry.builtinOem;
        if (!entry.virtualOem && entry.slot >= 0) {
            auto const& stack = player->getInventory().getItem(entry.slot);
            gun::NbtReader read = [&](std::vector<std::string> const& path, std::string const& key, int mode) {
                return nbt::readNbt(stack.mUserData.get(), path, key, mode);
            };
            tipLaserColor = gun::laser::stored(read, "");
            tipLore = stack.getCustomLore();
        }
    }
    else if (hover.kind == mdl::HitKind::PageUp) tip.push_back(tr("gui.tacz.refit.page_up", locale));
    else if (hover.kind == mdl::HitKind::PageDown) tip.push_back(tr("gui.tacz.refit.page_down", locale));
    else if (hoverSlot >= 0 && data->installed[static_cast<size_t>(hoverSlot)]) {
        attachmentId = data->installedId[static_cast<size_t>(hoverSlot)];
        tipBuiltin = data->installedBuiltin[static_cast<size_t>(hoverSlot)];
        auto const type = gun::AttachmentTypes[static_cast<size_t>(hoverSlot)].constant;
        auto const* root = player->getSelectedItem().mUserData.get();
        gun::NbtReader read = [&](std::vector<std::string> const& path, std::string const& key, int mode) {
            return nbt::readNbt(root, path, key, mode);
        };
        tipLaserColor = gun::laser::stored(read, type);
        auto const key = "Attachment" + std::string(type);
        if (root && root->contains(key, Tag::Compound)) {
            auto const& installed = (*root)[key].get<CompoundTag>();
            if (installed.contains("tag", Tag::Compound)) {
                auto const& tag = installed["tag"].get<CompoundTag>();
                if (tag.contains("display", Tag::Compound)) {
                    auto const& display = tag["display"].get<CompoundTag>();
                    if (display.contains("Lore", Tag::List))
                        for (auto const& line : display["Lore"].get<ListTag>()) {
                            if (line.is_string()) tipLore.push_back(line.get<StringTag>());
                        }
                }
            }
        }
    }
    if (!attachmentId.empty()) {
        auto const& attachment = attachmentTooltipLines(attachmentId, locale, tipLaserColor, tipLore, tipBuiltin);
        hud::drawAttachmentTooltip(context, font, attachment, pointer.x, pointer.y, size.x, size.y, 1, attachmentId,
            shooter::tooltipShiftHeld(), hud::TooltipSurface::Refit);
        return;
    }
    if (buttonTip && tip.empty()) tip.push_back(std::move(*buttonTip));
    if (diagramTip && tip.empty()) tip.push_back(std::move(*diagramTip));
    if (!tip.empty())
        hud::drawTooltip(context, font, tip, pointer.x, pointer.y, size.x, size.y, 1, {}, false, hud::TooltipSurface::Refit);
}

class RefitResultHandler final : public ll::network::PacketHandlerBase<RefitResultHandler, net::RefitResultPacket> {
public:
    void handlePacket(NetworkIdentifier const&, NetEventCallback&, ll::network::PacketSide, net::RefitResultPacket const& packet) const {
        if (!accepting || !packet.result || !proto::valid(*packet.result)) return;
        std::lock_guard lock(inboxMutex);
        if (inbox.size() < InboxLimit) inbox.push_back(*packet.result);
    }
};

void onModalPopped() {
    std::lock_guard lock(mutex);
    if (!scene) return;
    uploadColors(client ? client->getLocalPlayer() : nullptr, true); // Java onClose: the edited colours go up once
    ++stats.closes;
    stats.lastExit = pendingEscape ? "escape" : autoReason.empty() ? "popped" : autoReason;
    logger().info("[refit] closed n={} reason={} installs={} unloads={} results=success:{} refused:{} nospace:{} stale:{} error:{} timeouts={}",
        stats.closes, stats.lastExit, stats.installs, stats.unloads, stats.results[0], stats.results[1], stats.results[2],
        stats.results[3], stats.results[4], stats.timeouts);
    clearState();
}

} // namespace

void open(IClientInstance& current) {
    std::lock_guard lock(mutex);
    if (!modal::ready()) { logger().warn("[refit] open refused: hooks not ready"); return; }
    if (scene || modal::isOpen()) return;
    auto* player = current.getLocalPlayer();
    auto held = player ? nbt::readGun(player->getSelectedItem()) : std::nullopt;
    mdl::OpenInputs inputs;
    inputs.player = player != nullptr;
    inputs.hud = inputs.player && current.getScreenName().starts_with("hud_screen");
    inputs.spectator = inputs.player && player->isSpectator();
    inputs.gun = held && TaczMod::getInstance().gunPacks().gun(held->gunId);
    inputs.locked = inputs.gun && attachmentLocked(player->getSelectedItem());
    inputs.charging = inputs.gun && shooter::animationTiming().charging;
    if (auto refusal = mdl::openRefusal(inputs); refusal != mdl::OpenRefusal::None) {
        logger().info("[refit] open refused: reason={} screen={}", mdl::openRefusalName(refusal), current.getScreenName());
        return;
    }
    client = &current;
    openedPlayer = player;
    openedSlot = player->getSelectedItemSlot();
    openedGun = held->gunId;
    closing = false; pendingClick.reset(); pendingEscape = false; autoReason.clear();
    selected = -1; page = 0; message.clear(); pending.reset(); cache = {};
    viewWanted = model::refitview::None;
    clearInbox();
    accepting = true;
    model::refitview::controller().setOpen(true);
    scene = modal::open(current, {onModalPopped});
    if (!scene) {
        logger().warn("[refit] modal::open returned null");
        clearState();
        return;
    }
    ++stats.opens;
    logger().info("[refit] opened n={} screen={} gun={} slot={}", stats.opens, current.getScreenName(), openedGun.toString(), openedSlot);
}

std::string status() {
    std::lock_guard lock(mutex);
    return "opens=" + std::to_string(stats.opens) + " closes=" + std::to_string(stats.closes) + " installs=" + std::to_string(stats.installs)
        + " unloads=" + std::to_string(stats.unloads) + " timeouts=" + std::to_string(stats.timeouts);
}

void enable() {
    auto& bus = ll::event::EventBus::getInstance();

    logger().info("[refit] enabled hooksReady={}", modal::ready());

    listeners[0] = bus.emplaceListener<ll::event::BeforeUIRenderEvent>([](ll::event::BeforeUIRenderEvent& event) {
        std::lock_guard lock(mutex);
        if (!scene || !client || &event.uiRenderContext().mClient != client) return;
        if (!ownsTop()) return;
        event.cancel();
        // The event fires for every screen view drawn while our scene is on top (several per frame). Drawing the
        // translucent sprites on each one stacks their alpha, so draw only on the view of our own scene. If a
        // window with plenty of calls never sees our scene, draw on every call for the next window instead.
        UIScene const& current = event.uiRenderContext().mCurrentScene;
        bool ours = reinterpret_cast<AbstractScene const*>(&current) == scene.get();
        glm::vec2 viewSize = event.screenView().mSize;
        auto now = Clock::now();
        ++renderSeen;
        if (ours) ++renderOurs;
        bool draw = ours || renderDrawAll;
        if (draw) ++renderDrawn;
        if (now - renderWindow >= std::chrono::seconds(1)) {
            logger().info("[refit-render] seen={} ours={} drawn={} drawAll={} gui={}x{}", renderSeen, renderOurs, renderDrawn,
                renderDrawAll, viewSize.x, viewSize.y);
            renderDrawAll = renderSeen >= RenderFallbackMinCalls && renderOurs == 0;
            renderWindow = now; renderSeen = renderOurs = renderDrawn = 0;
        }
        if (draw) render(event);
    });

    listeners[1] = bus.emplaceListener<ll::event::input::MouseInputEvent>([](ll::event::input::MouseInputEvent& event) {
        std::lock_guard lock(mutex);
        if (!ownsTop()) return;
        if (event.actionButtonId() == MouseAction::ActionMove || event.actionButtonId() == MouseAction::ActionMoveRelative) return;
        if (event.actionButtonId() == MouseAction::ActionLeft && event.buttonData() == MouseAction::DataDown
            && inverseScale > 0 && std::isfinite(inverseScale)) {
            pendingClick = Click{event.x() * inverseScale, event.y() * inverseScale};
            leftDown = true;
            event.cancel();
            return;
        }
        if (event.actionButtonId() == MouseAction::ActionLeft && event.buttonData() == MouseAction::DataUp) {
            leftDown = false;
            if (inverseScale > 0 && std::isfinite(inverseScale)) releaseOverSlider = buttons::overSlider(event.x() * inverseScale, event.y() * inverseScale);
        }
        if (event.buttonData() != MouseAction::DataUp) event.cancel();
    });

    listeners[2] = bus.emplaceListener<ll::event::input::KeyInputEvent>([](ll::event::input::KeyInputEvent& event) {
        {
            std::lock_guard lock(mutex);
            if (ownsTop()) {
                auto held = [](int code) { return (GetKeyState(code) & 0x8000) != 0; };
                unsigned modifiers = (held(VK_LMENU) || held(VK_RMENU) ? gun::unload::Alt : 0)
                    | (held(VK_LCONTROL) || held(VK_RCONTROL) ? gun::unload::Ctrl : 0)
                    | (held(VK_LSHIFT) || held(VK_RSHIFT) ? gun::unload::Shift : 0);
                auto const rf = gun::unload::parseKey(config::clientConfig().refitKey);
                bool const closePressed = event.isDown()
                    && (event.keyCode() == 0x1B || (rf && rf->matches(event.keyCode(), modifiers)));
                if (closePressed) {
                    event.cancel();
                    if (closing) return;
                    pendingEscape = true;
                    closing = true;
                    model::refitview::controller().setOpen(false);
                    modal::scheduleClose(*client, scene.get());
                }
                return;
            }
        }
        if (!event.isDown() || event.controller().mTextboxIsFocused || modal::isOpen() || !shooter::inGameplay()) return;
        auto parsed = gun::unload::parseKey(config::clientConfig().refitKey);
        if (!parsed) return;
        auto held = [](int code) { return (GetKeyState(code) & 0x8000) != 0; };
        unsigned mods = (held(VK_LMENU) || held(VK_RMENU) ? gun::unload::Alt : 0)
            | (held(VK_LCONTROL) || held(VK_RCONTROL) ? gun::unload::Ctrl : 0)
            | (held(VK_LSHIFT) || held(VK_RSHIFT) ? gun::unload::Shift : 0);
        if (!parsed->matches(event.keyCode(), mods)) return;
        event.cancel();
        ll::thread::ClientThreadExecutor::getDefault().execute([] {
            if (modal::isOpen() || !shooter::inGameplay()) return;
            if (auto ci = ll::service::getClientInstance()) open(*ci);
        });
    });

    listeners[3] = bus.emplaceListener<ll::event::ClientExitLevelEvent>([](auto&) {
        std::lock_guard lock(mutex);
        modal::clear(scene.get());
        clearState();
    });
}

void onPackReload() {
    std::lock_guard lock(mutex);
    cache = {};
    buttons::reset();
    if (scene && client && !closing) {
        closing = true;
        model::refitview::controller().setOpen(false);
        autoReason = "pack-reload";
        pendingClick.reset();
        modal::scheduleClose(*client, scene.get());
    }
}

void disable() {
    auto& bus = ll::event::EventBus::getInstance();
    for (auto& listener : listeners) {
        if (listener) bus.removeListener(listener);
        listener = nullptr;
    }
    std::lock_guard lock(mutex);
    modal::clear(scene.get());
    clearState();
}

std::optional<int> previewLaserColor(pack::ResourceId const& gunId, std::string_view slotType) {
    std::lock_guard lock(mutex);
    if (!scene || closing || openedGun != gunId) return std::nullopt;
    return buttons::previewLaserColor(slotType);
}
} // namespace tacz::client::refit
