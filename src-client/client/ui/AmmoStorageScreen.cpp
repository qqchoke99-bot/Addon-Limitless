#include "client/ui/AmmoStorageScreen.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/client/ClientExitLevelEvent.h"
#include "ll/api/event/input/KeyInputEvent.h"
#include "ll/api/event/input/MouseInputEvent.h"
#include "ll/api/event/render/UIRenderEvent.h"
#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/network/packet/Packet.h"
#include "ll/api/service/TargetedBedrock.h"
#include "ll/api/thread/ClientThreadExecutor.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/game/IMinecraftGame.h"
#include "mc/client/gui/CaretMeasureData.h"
#include "mc/client/gui/Font.h"
#include "mc/client/gui/FontHandle.h"
#include "mc/client/gui/FontRepository.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/gui/TextMeasureData.h"
#include "mc/client/gui/controls/UIControl.h"
#include "mc/client/gui/controls/VisualTree.h"
#include "mc/client/gui/controls/renderers/GradientRenderer.h"
#include "mc/client/gui/screens/SceneFactory.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/gui/screens/ScreenController.h"
#include "mc/client/gui/screens/ScreenView.h"
#include "mc/client/gui/screens/UIScene.h"
#include "mc/client/gui/screens/controllers/ContainerScreenController.h"
#include "mc/client/gui/screens/interfaces/ISceneStack.h"
#include "mc/client/multiplayer/ClientLevel.h"
#include "mc/client/network/LegacyClientNetworkHandler.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/actor/ItemRenderer.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/core/string/StringHash.h"
#include "mc/deps/input/MouseAction.h"
#include "mc/deps/input/RectangleArea.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTexture.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTextureData.h"
#include "mc/deps/minecraft_renderer/renderer/IsMissingTexture.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/renderer/Camera.h"
#include "mc/deps/renderer/MatrixStack.h"
#include "mc/deps/shared_types/legacy/ContainerType.h"
#include "mc/locale/I18n.h"
#include "mc/locale/Localization.h"
#include "mc/network/packet/ContainerOpenPacket.h"
#include "mc/network/packet/ContainerOpenPacketPayload.h"
#include "mc/safety/RedactableString.h"
#include "mc/world/PlayerUIContainer.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/PlayerUISlot.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/Block.h"

#include "client/gameplay/AmmoBoxContainerHook.h"
#include "client/gameplay/ClientInputHandoff.h"
#include "client/gameplay/ClientShooter.h"
#include "client/render/HitboxDebug.h"
#include "client/render/TaczBlockRenderer.h"
#include "client/render/WorkbenchRenderer.h"
#include "client/ui/GunHud.h"
#include "client/ui/ModalScene.h"
#include "gun/WorkbenchCraft.h"
#include "mod/TaczMod.h"
#include "model/AmmoStorage.h"
#include "model/TaczBlocks.h"
#include "model/TooltipStyle.h"
#include "nbt/AmmoBoxItem.h"
#include "nbt/AmmoItem.h"
#include "nbt/PackItem.h"
#include "net/AmmoStoragePackets.h"
#include "pack/ItemTooltip.h"
#include "pack/PackItems.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace tacz::client::ammostorage {
namespace {

using Clock = std::chrono::steady_clock;
namespace as  = tacz::model::ammostorage;
namespace tip = tacz::model::tooltip;

auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

constexpr float GuiWidth     = 176.f;
constexpr float GuiHeight    = 194.f;
constexpr int   StorageRows  = 3;
constexpr int   StorageCols  = 9;
constexpr int   StorageSlots = StorageRows * StorageCols;
constexpr float InventoryX   = 8.f;
constexpr float StorageY     = 44.f;
constexpr float PlayerInvY   = 112.f;
constexpr float HotbarY      = 170.f;

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

struct MatrixScope {
    MatrixStack::MatrixStackRef ref;
    explicit MatrixScope(MatrixStack& s) : ref(s.push(false)) { ref.stack->_isDirty = true; }
    ~MatrixScope() {
        if (ref.stack && !ref.stack->stack->empty()) {
            ref.stack->_isDirty = true;
            if (ref.stack->sortOrigin->has_value()
                && (ref.stack->stack->size() - 1) <= ref.stack->sortOrigin->value()) {
                ref.stack->sortOrigin->reset();
            }
            ref.stack->stack->pop_back();
        }
        ref.mat   = nullptr;
        ref.stack = nullptr;
    }
};

struct Click {
    float x       = 0;
    float y       = 0;
    bool  isRight = false;
    bool  shift   = false;
};

struct QueuedMouseEvent {
    char              button = 0;
    int8_t            data   = 0;
    float             x      = 0.f;
    float             y      = 0.f;
    bool              shift  = false;
    Clock::time_point at{};
};

struct DragState {
    bool                 active              = false;
    bool                 isRight             = false;
    bool                 movedAcrossMultiple = false;
    std::vector<int32_t> slots;
};

struct ClientEntryView {
    net::AmmoStorageWireEntry wire;
    ItemStack                 sample;
};

std::recursive_mutex           mutex;
IClientInstance*               client       = nullptr;
LocalPlayer*                   openedPlayer = nullptr;
std::shared_ptr<AbstractScene> scene;
int32_t                        openedX              = 0;
int32_t                        openedY              = 0;
int32_t                        openedZ              = 0;
std::string                    openedBlockName;
int32_t                        openedContainerId    = 0;
int32_t                        openedCapacityStacks = as::IronCapacityStacks;
int64_t                        openedUsedStacks     = 0;
std::vector<ClientEntryView>   openedEntries;
net::AmmoStorageCursorWire     openedCursor;
ItemStack                      openedCursorStack;
float                          inverseScale        = 0.f;
float                          lastGuiScaleK       = 1.f;
float                          lastLeftPos         = 0.f;
float                          lastTopPos          = 0.f;
int                            lastHoveredVirtual  = -1;
int                            lastHoveredPlayer   = -1;
bool                           closing             = false;
bool                           closePacketSent     = false;
std::optional<Click>           pendingClick;
std::vector<QueuedMouseEvent>  pendingMouseEvents;
DragState                      dragState;
bool                           dragCancelNextUpLeft  = false;
bool                           dragCancelNextUpRight = false;
bool                           shiftDragActive       = false;
std::vector<int32_t>           shiftDraggedPlayerSlots;
std::vector<int32_t>           shiftDraggedVirtualCells;
Clock::time_point              lastLeftClickTime{};
int                            lastLeftClickPlayerSlot = -1;

// Multi-view render deduplication (same pattern as GunSmithTableScreen & RefitScreen)
Clock::time_point renderWindow           = Clock::now();
int               renderSeen             = 0;
int               renderOurs             = 0;
bool              renderDrawAll          = false;
constexpr int     RenderFallbackMinCalls = 30;

ll::event::ListenerPtr listeners[5];

struct PendingHybridOpen {
    net::AmmoStorageOpenPacket packet;
    Clock::time_point          receivedAt{};
};

std::weak_ptr<UIScene>          hybridScene;
std::optional<PendingHybridOpen> pendingHybridOpen;
bool                            hybridPending            = false;
Clock::time_point               hybridPendingAt{};
Clock::time_point               hybridOpenedAt{};
bool                            hybridWasOpen            = false;
bool                            hybridSeenOnTop          = false;
bool                            hybridUserClosing        = false;
bool                            hybridDisabledForSession = false;
bool                            hybridHooksReady         = false;
bool                            containerOpenHooked           = false;
bool                            createSceneHooked             = false;
bool                            autoPlaceHooked               = false;
bool                            topOverlayHooked              = false;
bool                            hybridTopHalfRenderedThisFrame = false;
thread_local bool               redirectNextInventoryToAmmoStorage = false;

bool ownsTop() { return client && scene && modal::isTop(*client, scene.get()); }

bool hybridActive() {
    auto hs = hybridScene.lock();
    if (!hs || !client || openedContainerId <= 0) return false;
    return modal::sceneStack(*client)->getTopScene() == reinterpret_cast<AbstractScene const*>(hs.get());
}

ItemStack buildAmmoSampleStack(net::AmmoStorageWireEntry const& entry) {
    ItemStack st;
    st.reinit(std::string(pack::itemType(pack::ItemKind::Ammo)), 1, 0);
    if (st.isNull()) return st;

    std::unique_ptr<CompoundTag> tag;
    if (!entry.userDataJson.empty()) {
        if (auto parsed = CompoundTag::fromSnbt(entry.userDataJson)) {
            tag = std::make_unique<CompoundTag>(std::move(*parsed));
        }
    }
    if (!tag) tag = std::make_unique<CompoundTag>();
    (*tag)[std::string(pack::identityKey(pack::ItemKind::Ammo))] = StringTag{entry.ammoId};
    st.setUserData(std::move(tag));
    return st;
}

ItemStack buildCursorStack(net::AmmoStorageCursorWire const& wire) {
    ItemStack st;
    if (wire.empty || wire.itemName.empty() || wire.count <= 0) return st;
    st.reinit(wire.itemName, wire.count, wire.aux);
    if (st.isNull()) return st;
    if (!wire.userDataSnbt.empty()) {
        if (auto parsed = CompoundTag::fromSnbt(wire.userDataSnbt)) {
            st.setUserData(std::make_unique<CompoundTag>(std::move(*parsed)));
        }
    }
    return st;
}

void setEntries(std::vector<net::AmmoStorageWireEntry> const& wireEntries) {
    openedEntries.clear();
    openedEntries.reserve(wireEntries.size());
    for (auto const& w : wireEntries) {
        ClientEntryView view;
        view.wire   = w;
        view.sample = buildAmmoSampleStack(w);
        openedEntries.push_back(std::move(view));
    }
}

void setCursor(net::AmmoStorageCursorWire const& wire) {
    openedCursor      = wire;
    openedCursorStack = buildCursorStack(wire);
    if (openedCursor.empty) {
        dragState = {};
    }
}

void sendClosePacket() {
    if (closePacketSent || openedContainerId <= 0) return;
    closePacketSent = true;
    if (net::AmmoStorageClosePacket::canSendToServer()) {
        net::AmmoStorageClosePacket{openedContainerId}.sendToServer();
    }
}

void clearState() {
    scene.reset();
    client               = nullptr;
    openedPlayer         = nullptr;
    openedX              = 0;
    openedY              = 0;
    openedZ              = 0;
    openedBlockName.clear();
    openedContainerId    = 0;
    openedCapacityStacks = as::IronCapacityStacks;
    openedUsedStacks     = 0;
    openedEntries.clear();
    openedCursor      = {};
    openedCursorStack = ItemStack{};
    lastHoveredVirtual  = -1;
    lastHoveredPlayer   = -1;
    closing             = false;
    closePacketSent     = false;
    pendingClick.reset();
    pendingMouseEvents.clear();
    dragState             = {};
    dragCancelNextUpLeft  = false;
    dragCancelNextUpRight = false;
    shiftDragActive       = false;
    shiftDraggedPlayerSlots.clear();
    shiftDraggedVirtualCells.clear();
    lastLeftClickPlayerSlot = -1;
    hybridScene.reset();
    pendingHybridOpen.reset();
    hybridPending                  = false;
    hybridWasOpen                  = false;
    hybridSeenOnTop                = false;
    hybridUserClosing              = false;
    hybridTopHalfRenderedThisFrame = false;
}

std::string currentLocale() { return getI18n().getCurrentLanguage()->getFullLanguageCode(); }

std::string tr(pack::GunPackRegistry const& packs, std::string const& key, std::string const& locale) {
    return packs.localize(key, locale);
}

std::string formatArgs(std::string text, std::initializer_list<std::string> args) {
    size_t idx = 0;
    for (auto const& arg : args) {
        ++idx;
        std::string const numbered = "%" + std::to_string(idx) + "$s";
        if (auto pos = text.find(numbered); pos != std::string::npos) {
            text.replace(pos, numbered.size(), arg);
            continue;
        }
        for (std::string_view marker : {"%s", "%d"}) {
            if (auto pos = text.find(marker); pos != std::string::npos) {
                text.replace(pos, marker.size(), arg);
                break;
            }
        }
    }
    return text;
}

std::shared_ptr<Font> bitmapFont(FontRepository const& repo) {
    auto const& originals = repo.mOriginalMinecraftFonts.get();
    if (auto it = originals.find(repo.mDefaultFontId); it != originals.end() && it->second) return it->second;
    return repo.mFontHandle->mDefaultFont;
}

mce::Color colorHex(uint32_t rgb, float alpha = 1.f) {
    return mce::Color{
        static_cast<float>((rgb >> 16) & 0xFFu) / 255.f,
        static_cast<float>((rgb >> 8) & 0xFFu) / 255.f,
        static_cast<float>(rgb & 0xFFu) / 255.f,
        alpha,
    };
}

void fillRect(MinecraftUIRenderContext& context, Rect r, mce::Color color, float alpha = 1.f) {
    if (r.w <= 0 || r.h <= 0) return;
    context.fillRectangle(RectangleArea{r.x, r.x + r.w, r.y, r.y + r.h}, color, alpha);
}

std::optional<mce::TexturePtr> resolveUiTexture(MinecraftUIRenderContext& context, std::string_view path) {
    for (ResourceFileSystem fs : {ResourceFileSystem::UserPackage, ResourceFileSystem::AppPackage}) {
        auto tex = context.getTexture(ResourceLocation(Core::PathView(path), fs), false);
        auto const& data = tex.mClientTexture;
        if (data && data->mClientTexture.get() && data->mIsMissingTexture != IsMissingTexture::Yes) {
            return tex;
        }
    }
    return std::nullopt;
}

bool drawNineSliceResolvedTexture(
    MinecraftUIRenderContext& context,
    mce::TexturePtr const&    tex,
    Rect                      r,
    tip::SliceStyle const&    slice
) {
    auto const& data = tex.mClientTexture;
    if (!data || !data->mClientTexture.get()) return false;
    auto const quads = tip::buildNineSliceQuads(r.x, r.y, r.w, r.h, slice);
    if (quads.count == 0) return false;
    auto const& clientTex = data->mClientTexture.get();
    for (size_t i = 0; i < quads.count; ++i) {
        auto const& q = quads.quads[i];
        context.drawImage(clientTex, {q.x, q.y}, {q.w, q.h}, {q.u, q.v}, {q.du, q.dv}, false);
    }
    return true;
}

void drawBeveledPanel(MinecraftUIRenderContext& context, Rect r, float k) {
    fillRect(context, r, colorHex(0xC6C6C6), 1.f);
    fillRect(context, {r.x, r.y, r.w, 1.f * k}, colorHex(0xFFFFFF), 1.f);
    fillRect(context, {r.x, r.y, 1.f * k, r.h}, colorHex(0xFFFFFF), 1.f);
    fillRect(context, {r.x, r.y + r.h - 1.f * k, r.w, 1.f * k}, colorHex(0x555555), 1.f);
    fillRect(context, {r.x + r.w - 1.f * k, r.y, 1.f * k, r.h}, colorHex(0x555555), 1.f);
    fillRect(context, {r.x - 1.f * k, r.y - 1.f * k, r.w + 2.f * k, 1.f * k}, colorHex(0x000000), 1.f);
    fillRect(context, {r.x - 1.f * k, r.y + r.h, r.w + 2.f * k, 1.f * k}, colorHex(0x000000), 1.f);
    fillRect(context, {r.x - 1.f * k, r.y, 1.f * k, r.h}, colorHex(0x000000), 1.f);
    fillRect(context, {r.x + r.w, r.y, 1.f * k, r.h}, colorHex(0x000000), 1.f);
}

void drawRecessedSlot(MinecraftUIRenderContext& context, float x18, float y18, float k) {
    float const s = 18.f * k;
    float const t = 1.f * k;
    fillRect(context, {x18, y18, s, s}, colorHex(0x8B8B8B), 1.f);
    fillRect(context, {x18, y18, s - t, t}, colorHex(0x373737), 1.f);
    fillRect(context, {x18, y18, t, s - t}, colorHex(0x373737), 1.f);
    fillRect(context, {x18 + t, y18 + s - t, s - t, t}, colorHex(0xFFFFFF), 1.f);
    fillRect(context, {x18 + s - t, y18 + t, t, s - t}, colorHex(0xFFFFFF), 1.f);
}

void drawTextScaled(
    MinecraftUIRenderContext& context,
    Font&                     font,
    float                     x,
    float                     y,
    std::string               value,
    mce::Color                color,
    float                     fontScale = 1.f,
    bool                      shadow    = false
) {
    if (value.empty()) return;
    TextMeasureData const  measure{fontScale, 0, shadow, false, false, ::ui::TextAlignment::Left};
    CaretMeasureData const caret{-1, false};
    context.drawText(
        font,
        RectangleArea{x, x + 512.f, y, y + 10.f * fontScale},
        std::move(value),
        color,
        color.a,
        ::ui::TextAlignment::Left,
        measure,
        caret
    );
}

int playerSlotForRowCol(int row, int col) {
    // Rows 0..2 are main inventory (slots 9..35); row 3 is hotbar (slots 0..8).
    return row < 3 ? (9 + row * 9 + col) : col;
}

Rect scaledRect(float leftPos, float topPos, float k, float ox, float oy, float w, float h) {
    return {leftPos + ox * k, topPos + oy * k, w * k, h * k};
}

int hitTestVirtualCell(float mx, float my, float leftPos, float topPos, float k) {
    for (int cell = 0; cell < StorageSlots; ++cell) {
        int const  col   = cell % StorageCols;
        int const  row   = cell / StorageCols;
        Rect const slotR = scaledRect(
            leftPos, topPos, k, InventoryX + static_cast<float>(col) * 18.f, StorageY + static_cast<float>(row) * 18.f, 16.f, 16.f
        );
        if (slotR.contains(mx, my)) return cell;
    }
    return -1;
}

int hitTestPlayerSlot(float mx, float my, float leftPos, float topPos, float k, int invSize) {
    for (int row = 0; row < 4; ++row) {
        float const baseY = row < 3 ? (PlayerInvY + static_cast<float>(row) * 18.f) : HotbarY;
        for (int col = 0; col < 9; ++col) {
            Rect const slotR = scaledRect(leftPos, topPos, k, InventoryX + static_cast<float>(col) * 18.f, baseY, 16.f, 16.f);
            if (!slotR.contains(mx, my)) continue;
            int const pSlot = playerSlotForRowCol(row, col);
            if (pSlot >= 0 && pSlot < invSize) return pSlot;
            return -1;
        }
    }
    return -1;
}

int maxStackLimitFor(ItemStackBase const& stack, pack::GunPackRegistry const* packs) {
    if (stack.isNull()) return 64;
    if (packs) {
        if (auto ammoId = nbt::readAmmoId(stack)) {
            if (auto const* ammoEntry = packs->ammo(*ammoId)) {
                return std::clamp(pack::ammoStackLimit(ammoEntry->index.stackSize), 1, 64);
            }
        }
    }
    int const nativeMax = static_cast<int>(stack.getMaxStackSize());
    return nativeMax > 0 ? nativeMax : 64;
}

bool compatibleWithCursor(ItemStack const& slotStack, pack::GunPackRegistry const* packs) {
    if (openedCursor.empty || openedCursorStack.isNull()) return false;
    if (slotStack.isNull()) return true;
    if (!(slotStack.getTypeName() == openedCursorStack.getTypeName()
          && slotStack.getAuxValue() == openedCursorStack.getAuxValue()
          && slotStack.hasSameUserData(openedCursorStack))) {
        return false;
    }
    return static_cast<int>(slotStack.mCount) < maxStackLimitFor(slotStack, packs);
}

void sendClickAction(
    int32_t              entryId,
    uint8_t              action,
    int32_t              playerSlot = -1,
    int32_t              auxParam   = 0,
    std::vector<int32_t> dragSlots  = {}
) {
    if (!net::AmmoStorageClickPacket::canSendToServer() || openedContainerId <= 0) return;
    net::AmmoStorageClickPacket{openedContainerId, entryId, action, playerSlot, auxParam, std::move(dragSlots)}
        .sendToServer();
}

void processPendingClick(Click const& click, LocalPlayer& player, float leftPos, float topPos, float k) {
    auto const& inventory = player.getInventory();
    int const   invSize   = inventory.getContainerSize();

    Rect const panelR = scaledRect(leftPos, topPos, k, 0.f, 0.f, GuiWidth, GuiHeight);
    if (!panelR.contains(click.x, click.y)) {
        if (!openedCursor.empty) {
            uint8_t const action = static_cast<uint8_t>(
                click.isRight ? net::AmmoStorageClickAction::DropCursorOne : net::AmmoStorageClickAction::DropCursorAll
            );
            sendClickAction(-1, action);
        }
        return;
    }

    int const cell = hitTestVirtualCell(click.x, click.y, leftPos, topPos, k);
    if (cell >= 0) {
        int32_t const entryId =
            cell < static_cast<int>(openedEntries.size()) ? openedEntries[static_cast<size_t>(cell)].wire.id : -1;
        uint8_t const action = click.shift
                                 ? static_cast<uint8_t>(net::AmmoStorageClickAction::QuickMove)
                                 : (click.isRight
                                        ? static_cast<uint8_t>(net::AmmoStorageClickAction::PickupHalf)
                                        : static_cast<uint8_t>(net::AmmoStorageClickAction::Pickup));
        sendClickAction(entryId, action, -1);
        return;
    }

    int const pSlot = hitTestPlayerSlot(click.x, click.y, leftPos, topPos, k, invSize);
    if (pSlot >= 0) {
        uint8_t const action = click.shift
                                 ? static_cast<uint8_t>(net::AmmoStorageClickAction::PlayerQuickMove)
                                 : (click.isRight
                                        ? static_cast<uint8_t>(net::AmmoStorageClickAction::PickupHalf)
                                        : static_cast<uint8_t>(net::AmmoStorageClickAction::Pickup));
        sendClickAction(-1, action, pSlot);
    }
}

void processQueuedMouseEvents(
    LocalPlayer&                 player,
    float                        leftPos,
    float                        topPos,
    float                        k,
    pack::GunPackRegistry const* packs
) {
    if (pendingMouseEvents.empty()) return;
    auto events = std::move(pendingMouseEvents);
    pendingMouseEvents.clear();

    auto const& inventory = player.getInventory();
    int const   invSize   = inventory.getContainerSize();

    for (auto const& ev : events) {
        if (ev.button == MouseAction::ActionMove) {
            if (dragState.active && !openedCursor.empty) {
                int const pSlot = hitTestPlayerSlot(ev.x, ev.y, leftPos, topPos, k, invSize);
                if (pSlot >= 0 && compatibleWithCursor(inventory.getItem(pSlot), packs)) {
                    if (std::find(dragState.slots.begin(), dragState.slots.end(), pSlot) == dragState.slots.end()) {
                        dragState.slots.push_back(pSlot);
                        if (dragState.slots.size() > 1) {
                            dragState.movedAcrossMultiple = true;
                        }
                    }
                }
            } else if (shiftDragActive) {
                if (!ev.shift) {
                    shiftDragActive = false;
                    shiftDraggedPlayerSlots.clear();
                    shiftDraggedVirtualCells.clear();
                } else {
                    int const cell = hitTestVirtualCell(ev.x, ev.y, leftPos, topPos, k);
                    if (cell >= 0 && cell < static_cast<int>(openedEntries.size())) {
                        if (std::find(shiftDraggedVirtualCells.begin(), shiftDraggedVirtualCells.end(), cell)
                            == shiftDraggedVirtualCells.end()) {
                            shiftDraggedVirtualCells.push_back(cell);
                            sendClickAction(
                                openedEntries[static_cast<size_t>(cell)].wire.id,
                                static_cast<uint8_t>(net::AmmoStorageClickAction::QuickMove),
                                -1
                            );
                        }
                    } else {
                        int const pSlot = hitTestPlayerSlot(ev.x, ev.y, leftPos, topPos, k, invSize);
                        if (pSlot >= 0 && !inventory.getItem(pSlot).isNull()
                            && std::find(shiftDraggedPlayerSlots.begin(), shiftDraggedPlayerSlots.end(), pSlot)
                                   == shiftDraggedPlayerSlots.end()) {
                            shiftDraggedPlayerSlots.push_back(pSlot);
                            sendClickAction(
                                -1,
                                static_cast<uint8_t>(net::AmmoStorageClickAction::PlayerQuickMove),
                                pSlot
                            );
                        }
                    }
                }
            }
            continue;
        }

        if (ev.button == MouseAction::ActionLeft || ev.button == MouseAction::ActionRight) {
            bool const isRight = (ev.button == MouseAction::ActionRight);
            if (ev.data == MouseAction::DataDown) {
                if (!isRight && !ev.shift) {
                    int const pSlot = hitTestPlayerSlot(ev.x, ev.y, leftPos, topPos, k, invSize);
                    if (pSlot >= 0 && pSlot == lastLeftClickPlayerSlot
                        && ev.at - lastLeftClickTime <= std::chrono::milliseconds(250)) {
                        lastLeftClickPlayerSlot = -1;
                        dragState               = {};
                        dragCancelNextUpLeft    = false;
                        dragCancelNextUpRight   = false;
                        sendClickAction(-1, static_cast<uint8_t>(net::AmmoStorageClickAction::DoubleClickGather), pSlot);
                        continue;
                    }
                }

                if (ev.shift && !isRight) {
                    int const cell  = hitTestVirtualCell(ev.x, ev.y, leftPos, topPos, k);
                    int const pSlot = hitTestPlayerSlot(ev.x, ev.y, leftPos, topPos, k, invSize);
                    shiftDragActive = true;
                    shiftDraggedPlayerSlots.clear();
                    shiftDraggedVirtualCells.clear();
                    if (cell >= 0) shiftDraggedVirtualCells.push_back(cell);
                    if (pSlot >= 0) shiftDraggedPlayerSlots.push_back(pSlot);
                    lastLeftClickPlayerSlot = -1;
                    processPendingClick(Click{ev.x, ev.y, false, true}, player, leftPos, topPos, k);
                    continue;
                }

                if (!openedCursor.empty && !ev.shift) {
                    Rect const panelR = scaledRect(leftPos, topPos, k, 0.f, 0.f, GuiWidth, GuiHeight);
                    if (panelR.contains(ev.x, ev.y)) {
                        int const pSlot = hitTestPlayerSlot(ev.x, ev.y, leftPos, topPos, k, invSize);
                        if (pSlot >= 0 && compatibleWithCursor(inventory.getItem(pSlot), packs)) {
                            dragState                     = {};
                            dragState.active              = true;
                            dragState.isRight             = isRight;
                            dragState.movedAcrossMultiple = false;
                            dragState.slots.push_back(pSlot);
                            if (isRight) {
                                dragCancelNextUpRight = true;
                            } else {
                                dragCancelNextUpLeft = true;
                            }
                            if (!isRight) {
                                lastLeftClickPlayerSlot = pSlot;
                                lastLeftClickTime       = ev.at;
                            } else {
                                lastLeftClickPlayerSlot = -1;
                            }
                            continue;
                        }
                    }
                }

                if (!isRight && !ev.shift) {
                    lastLeftClickPlayerSlot = hitTestPlayerSlot(ev.x, ev.y, leftPos, topPos, k, invSize);
                    lastLeftClickTime       = ev.at;
                } else {
                    lastLeftClickPlayerSlot = -1;
                }

                processPendingClick(Click{ev.x, ev.y, isRight, ev.shift}, player, leftPos, topPos, k);
                continue;
            }

            if (ev.data == MouseAction::DataUp) {
                if (!isRight && shiftDragActive) {
                    shiftDragActive = false;
                    shiftDraggedPlayerSlots.clear();
                    shiftDraggedVirtualCells.clear();
                }
                if (dragState.active && dragState.isRight == isRight) {
                    DragState finished = std::exchange(dragState, {});
                    if (isRight) {
                        dragCancelNextUpRight = false;
                    } else {
                        dragCancelNextUpLeft = false;
                    }
                    if (finished.movedAcrossMultiple && finished.slots.size() > 1) {
                        sendClickAction(
                            -1,
                            static_cast<uint8_t>(net::AmmoStorageClickAction::DragSplit),
                            -1,
                            isRight ? 1 : 0,
                            std::move(finished.slots)
                        );
                    } else if (!finished.slots.empty()) {
                        uint8_t const action = static_cast<uint8_t>(
                            isRight ? net::AmmoStorageClickAction::PickupHalf : net::AmmoStorageClickAction::Pickup
                        );
                        sendClickAction(-1, action, finished.slots.front());
                    }
                }
            }
        }
    }
}

void render(ll::event::UIRenderEvent& event) {
    auto&     context = event.uiRenderContext();
    auto&     view    = event.screenView();
    glm::vec2 size    = view.mSize;
    inverseScale      = context.mClient.getGuiData()->mInvGuiScale;
    glm::vec2 pointer = view.mPointerLocationPrevious;

    auto* player   = client->getLocalPlayer();
    bool  closeNow = !player || player != openedPlayer || !player->isAlive() || player->isDead() || player->isSpectator();
    if (!closeNow) {
        auto const&  p  = player->getPosition();
        double const dx = static_cast<double>(p.x) - (static_cast<double>(openedX) + 0.5);
        double const dy = static_cast<double>(p.y) - (static_cast<double>(openedY) + 0.5);
        double const dz = static_cast<double>(p.z) - (static_cast<double>(openedZ) + 0.5);
        if (dx * dx + dy * dy + dz * dz > gun::workbench::MaxInteractDistance * gun::workbench::MaxInteractDistance) {
            closeNow = true;
        }
    }
    if (closeNow) {
        if (!closing) {
            closing = true;
            pendingClick.reset();
            pendingMouseEvents.clear();
            dragState             = {};
            dragCancelNextUpLeft  = false;
            dragCancelNextUpRight = false;
            shiftDragActive       = false;
            shiftDraggedPlayerSlots.clear();
            shiftDraggedVirtualCells.clear();
            sendClosePacket();
            modal::scheduleClose(*client, scene.get());
        }
        return;
    }

    auto fontRepo = context.mClient.getMinecraftGame_DEPRECATED().getFontRepository();
    auto fontPtr  = bitmapFont(*fontRepo);
    if (!fontPtr) return;
    auto& font = *fontPtr;

    auto const packs  = TaczMod::getInstance().gunPacksSnapshot();
    auto const locale = currentLocale();

    float const k =
        std::min(1.f, std::min(std::max(100.f, size.x - 16.f) / GuiWidth, std::max(100.f, size.y - 16.f) / GuiHeight));
    float const leftPos = std::floor((size.x - GuiWidth * k) * 0.5f);
    float const topPos  = std::floor((size.y - GuiHeight * k) * 0.5f);
    lastGuiScaleK       = k;
    lastLeftPos         = leftPos;
    lastTopPos          = topPos;

    auto S = [&](float ox, float oy, float w, float h) -> Rect { return scaledRect(leftPos, topPos, k, ox, oy, w, h); };

    if (!closing) {
        processQueuedMouseEvents(*player, leftPos, topPos, k, packs.get());
    }
    if (auto click = std::exchange(pendingClick, std::nullopt); click && !closing) {
        processPendingClick(*click, *player, leftPos, topPos, k);
    }

    auto&     inventory = player->getInventory();
    int const invSize   = inventory.getContainerSize();

    mce::Color const White{1.f, 1.f, 1.f, 1.f};
    mce::Color const Black{0.f, 0.f, 0.f, 1.f};
    mce::Color const TitleGray = colorHex(0x404040);

    // 1. Dark backdrop
    fillRect(context, {0, 0, size.x, size.y}, Black, 0.4f);
    context.flushImages(White, 1.f, HashedString{"ui_fillColor"});

    // 2. Container panel & slot frames using Bedrock UI nine-slice textures with beveled fallback
    Rect const panelRect = S(0.f, 0.f, GuiWidth, GuiHeight);
    tip::SliceStyle const panelSlice{
        4.f * k, 4.f * k, 4.f * k, 4.f * k, {0.f, 0.25f, 0.75f, 1.f}, {0.f, 0.25f, 0.75f, 1.f}, 0
    };
    auto const panelTex = resolveUiTexture(context, "textures/ui/dialog_background_opaque");
    bool const panelTextured = panelTex && drawNineSliceResolvedTexture(context, *panelTex, panelRect, panelSlice);
    if (panelTextured) {
        context.flushImages(White, 1.f, HashedString{"ui_textured_and_glcolor"});
    } else {
        drawBeveledPanel(context, panelRect, k);
        context.flushImages(White, 1.f, HashedString{"ui_fillColor"});
    }

    tip::SliceStyle const cellSlice{
        1.f * k,
        1.f * k,
        1.f * k,
        1.f * k,
        {0.f, 0.2f, 0.8f, 1.f},
        {0.f, 0.2f, 0.8f, 1.f},
        0
    };
    auto const cellTex = resolveUiTexture(context, "textures/ui/cell_image");
    bool       cellTextured = false;
    if (cellTex) {
        cellTextured = true;
        for (int cell = 0; cell < StorageSlots; ++cell) {
            int const  col = cell % StorageCols;
            int const  row = cell / StorageCols;
            Rect const cr  = S(7.f + static_cast<float>(col) * 18.f, 43.f + static_cast<float>(row) * 18.f, 18.f, 18.f);
            if (!drawNineSliceResolvedTexture(context, *cellTex, cr, cellSlice)) {
                cellTextured = false;
            }
        }
        for (int row = 0; row < 4; ++row) {
            float const baseY = row < 3 ? (111.f + static_cast<float>(row) * 18.f) : 169.f;
            for (int col = 0; col < 9; ++col) {
                Rect const cr = S(7.f + static_cast<float>(col) * 18.f, baseY, 18.f, 18.f);
                if (!drawNineSliceResolvedTexture(context, *cellTex, cr, cellSlice)) {
                    cellTextured = false;
                }
            }
        }
        context.flushImages(White, 1.f, HashedString{"ui_textured_and_glcolor"});
    }
    if (!cellTextured) {
        for (int cell = 0; cell < StorageSlots; ++cell) {
            int const col = cell % StorageCols;
            int const row = cell / StorageCols;
            drawRecessedSlot(
                context,
                leftPos + (7.f + static_cast<float>(col) * 18.f) * k,
                topPos + (43.f + static_cast<float>(row) * 18.f) * k,
                k
            );
        }
        for (int row = 0; row < 4; ++row) {
            float const baseY = row < 3 ? (111.f + static_cast<float>(row) * 18.f) : 169.f;
            for (int col = 0; col < 9; ++col) {
                drawRecessedSlot(context, leftPos + (7.f + static_cast<float>(col) * 18.f) * k, topPos + baseY * k, k);
            }
        }
    }

    // 3. Capacity fill bar
    double const fullness = openedCapacityStacks <= 0
                              ? 0.0
                              : std::min(1.0, static_cast<double>(openedUsedStacks) / static_cast<double>(openedCapacityStacks));
    uint32_t const barRgb = as::fillColorRgb(openedUsedStacks, openedCapacityStacks);
    fillRect(context, S(8.f, 31.f, 160.f, 6.f), colorHex(0x373737), 1.f);
    fillRect(context, S(9.f, 32.f, 158.f, 4.f), colorHex(0x777777), 1.f);
    float const fillW = static_cast<float>(std::llround(158.0 * fullness));
    if (fillW > 0.f) {
        fillRect(context, S(9.f, 32.f, fillW, 4.f), colorHex(barRgb), 1.f);
    }

    // 4. Collect items & detect hover / drag highlights
    struct GuiItemDrawOp {
        ItemStack const* stack = nullptr;
        float            x = 0, y = 0, scale = 1.f;
    };
    struct DurabilityBarOp {
        float      x = 0, y = 0, scale = 1.f, widthPx = 0.f;
        mce::Color color;
    };
    struct CountTextOp {
        float       rightX = 0;
        float       y      = 0;
        float       scale  = 1.f;
        std::string text;
    };
    std::vector<GuiItemDrawOp>   guiItems;
    std::vector<DurabilityBarOp> durabilityBars;
    std::vector<CountTextOp>     countLabels;

    auto pushDurabilityBar = [&](ItemStack const& st, float x, float y, float scale) {
        if (st.isNull() || !st.isDamaged()) return;
        if (Item const* itemDef = st.mItem.get()) {
            int const maxDmg = static_cast<int>(itemDef->getMaxDamage());
            int const dmg    = static_cast<int>(st.getDamageValue());
            if (maxDmg > 0) {
                float const frac = std::clamp(static_cast<float>(maxDmg - dmg) / static_cast<float>(maxDmg), 0.f, 1.f);
                float const w    = std::clamp(std::ceil(13.0f * frac), 0.f, 13.0f);
                float const h6   = frac * 2.0f;
                float const r    = std::clamp(2.0f - h6, 0.f, 1.f);
                float const g    = std::clamp(h6, 0.f, 1.f);
                durabilityBars.push_back({x, y, scale, w, mce::Color{r, g, 0.f, 1.f}});
            }
        }
    };

    std::unordered_map<int32_t, int> dragPreviewCounts;
    int                              totalDragPlaced = 0;
    if (dragState.active && dragState.movedAcrossMultiple && dragState.slots.size() > 1 && !openedCursor.empty
        && !openedCursorStack.isNull()) {
        int const            limit = maxStackLimitFor(openedCursorStack, packs.get());
        std::vector<int32_t> validSlots;
        validSlots.reserve(dragState.slots.size());
        for (int32_t s : dragState.slots) {
            if (s < 0 || s >= invSize) continue;
            if (std::find(validSlots.begin(), validSlots.end(), s) != validSlots.end()) continue;
            if (!compatibleWithCursor(inventory.getItem(s), packs.get())) continue;
            validSlots.push_back(s);
        }
        if (!validSlots.empty()) {
            int const perSlot =
                dragState.isRight ? 1 : std::max(1, openedCursor.count / static_cast<int>(validSlots.size()));
            int remaining = openedCursor.count;
            for (int32_t s : validSlots) {
                if (remaining <= 0) break;
                ItemStack const& cur      = inventory.getItem(s);
                int const        curCount = cur.isNull() ? 0 : static_cast<int>(cur.mCount);
                int const        headroom = std::max(0, limit - curCount);
                int const        add      = std::min({headroom, perSlot, remaining});
                if (add > 0) {
                    dragPreviewCounts[s] = curCount + add;
                    remaining -= add;
                    totalDragPlaced += add;
                }
            }
        }
    }

    int              hoveredVirtual     = -1;
    int              hoveredPlayer      = -1;
    ItemStack const* hoveredPlayerStack = nullptr;

    for (int cell = 0; cell < StorageSlots; ++cell) {
        int const  col   = cell % StorageCols;
        int const  row   = cell / StorageCols;
        Rect const slotR = S(InventoryX + static_cast<float>(col) * 18.f, StorageY + static_cast<float>(row) * 18.f, 16.f, 16.f);
        if (cell < static_cast<int>(openedEntries.size())) {
            auto const& entry = openedEntries[static_cast<size_t>(cell)];
            if (!entry.sample.isNull()) {
                guiItems.push_back({&entry.sample, slotR.x, slotR.y, k});
            }
            countLabels.push_back({
                slotR.x + 17.f * k,
                slotR.y + 11.f * k,
                0.666f * k,
                as::AmmoStorageState::formatCompactCount(entry.wire.count),
            });
        }
        if (slotR.contains(pointer.x, pointer.y)) {
            hoveredVirtual = cell;
            fillRect(context, slotR, White, 0.45f);
        }
    }

    for (int row = 0; row < 4; ++row) {
        float const baseY = row < 3 ? (PlayerInvY + static_cast<float>(row) * 18.f) : HotbarY;
        for (int col = 0; col < 9; ++col) {
            Rect const slotR = S(InventoryX + static_cast<float>(col) * 18.f, baseY, 16.f, 16.f);
            int const  pSlot = playerSlotForRowCol(row, col);
            if (pSlot >= 0 && pSlot < invSize) {
                ItemStack const& st     = inventory.getItem(pSlot);
                auto const       dragIt = dragPreviewCounts.find(pSlot);
                if (dragIt != dragPreviewCounts.end()) {
                    ItemStack const* previewStack = !st.isNull() ? &st : &openedCursorStack;
                    if (previewStack && !previewStack->isNull()) {
                        guiItems.push_back({previewStack, slotR.x, slotR.y, k});
                        pushDurabilityBar(*previewStack, slotR.x, slotR.y, k);
                    }
                    if (dragIt->second > 1) {
                        countLabels.push_back({
                            slotR.x + 17.f * k,
                            slotR.y + 9.f * k,
                            0.85f * k,
                            std::to_string(dragIt->second),
                        });
                    }
                    fillRect(context, slotR, White, 0.35f);
                } else if (!st.isNull()) {
                    guiItems.push_back({&st, slotR.x, slotR.y, k});
                    pushDurabilityBar(st, slotR.x, slotR.y, k);
                    if (st.mCount > 1) {
                        countLabels.push_back({
                            slotR.x + 17.f * k,
                            slotR.y + 9.f * k,
                            0.85f * k,
                            std::to_string(st.mCount),
                        });
                    }
                }
                if (slotR.contains(pointer.x, pointer.y)) {
                    hoveredPlayer      = pSlot;
                    hoveredPlayerStack = &st;
                    fillRect(context, slotR, White, 0.45f);
                }
            }
        }
    }
    lastHoveredVirtual = hoveredVirtual;
    lastHoveredPlayer  = hoveredPlayer;

    context.flushImages(White, 1.f, HashedString{"ui_fillColor"});

    // 5. Render slot item icons & cursor item icon through MCAPI ItemRenderer::renderGuiItemNew
    auto renderItemOps = [&](std::vector<GuiItemDrawOp> const& ops, float extraDepth) {
        if (ops.empty()) return;
        auto&                      worldStack = context.mScreenContext.camera.worldMatrixStack.get();
        std::optional<MatrixScope> depthScope;
        glm::mat4                  worldBefore(1.f);
        glm::mat4                  shiftedWorld(1.f);
        if (!worldStack.stack->empty()) {
            worldBefore = worldStack.top()._m.get();
            float p22   = 0.f;
            if (!context.mScreenContext.camera.projectionMatrixStack->stack->empty()) {
                p22 = context.mScreenContext.camera.projectionMatrixStack->top()._m.get()[2][2];
            }
            float const depthOffset = (std::isfinite(p22) && p22 < -1e-6f) ? extraDepth : -extraDepth;
            shiftedWorld            = glm::translate(worldBefore, {0.f, 0.f, depthOffset});
            depthScope.emplace(worldStack);
            depthScope->ref.mat->_m = shiftedWorld;
        }
        BaseActorRenderContext barc(
            context.mScreenContext,
            context.mClient,
            context.mClient.getMinecraftGame_DEPRECATED()
        );
        for (auto const& op : ops) {
            if (!op.stack || op.stack->isNull()) continue;
            if (depthScope) {
                bool const customQuad = workbenchrender::isWorkbenchItem(*op.stack)
                                     || blockrender::isTaczDecorationItem(*op.stack)
                                     || blockrender::isCustomBlockGuiItem(*op.stack)
                                     || (!nbt::isAmmoBoxItem(*op.stack) && nbt::readItemIdentity(*op.stack).has_value());
                depthScope->ref.mat->_m = customQuad ? worldBefore : shiftedWorld;
                worldStack._isDirty     = true;
            }
            barc.mItemRenderer.renderGuiItemNew(
                barc, *op.stack, 0, op.x, op.y, false, 1.f, 1.f, op.scale, 0
            );
            bool const customQuad = workbenchrender::isWorkbenchItem(*op.stack)
                                 || blockrender::isTaczDecorationItem(*op.stack)
                                 || blockrender::isCustomBlockGuiItem(*op.stack)
                                 || (!nbt::isAmmoBoxItem(*op.stack) && nbt::readItemIdentity(*op.stack).has_value());
            if (!customQuad && op.stack->isEnchanted()) {
                barc.mItemRenderer.renderGuiItemNew(
                    barc, *op.stack, 0, op.x, op.y, true, 1.f, 1.f, op.scale, 0
                );
            }
        }
    };
    renderItemOps(guiItems, 150.f);
    if (!durabilityBars.empty()) {
        for (auto const& bar : durabilityBars) {
            fillRect(
                context,
                {bar.x + 2.f * bar.scale, bar.y + 13.f * bar.scale, 13.f * bar.scale, 2.f * bar.scale},
                Black,
                1.f
            );
            if (bar.widthPx > 0.f) {
                fillRect(
                    context,
                    {bar.x + 2.f * bar.scale, bar.y + 13.f * bar.scale, bar.widthPx * bar.scale, 1.f * bar.scale},
                    bar.color,
                    1.f
                );
            }
        }
        context.flushImages(White, 1.f, HashedString{"ui_fillColor"});
    }

    // 6. Labels & item counts (drawn on top of slot icons)
    {
        std::string title = tr(*packs, "gui.tacz.ammo_storage.title", locale);
        if (title.empty() || title == "gui.tacz.ammo_storage.title") {
            title = locale.starts_with("zh") ? "弹药存储" : "Ammo Storage";
        }
        drawTextScaled(context, font, leftPos + 8.f * k, topPos + 6.f * k, std::move(title), TitleGray, k, false);

        std::string capText = formatArgs(
            tr(*packs, "gui.tacz.ammo_storage.capacity", locale),
            {std::to_string(openedUsedStacks), std::to_string(openedCapacityStacks)}
        );
        drawTextScaled(context, font, leftPos + 8.f * k, topPos + 18.f * k, std::move(capText), TitleGray, k, false);

        std::string typesText = formatArgs(
            tr(*packs, "gui.tacz.ammo_storage.types", locale),
            {std::to_string(openedEntries.size()), std::to_string(StorageSlots)}
        );
        float const      typesW = static_cast<float>(context.getLineLength(font, typesText, k, false));
        mce::Color const typesCol =
            static_cast<int>(openedEntries.size()) >= StorageSlots ? colorHex(0xAA3030) : TitleGray;
        drawTextScaled(
            context,
            font,
            leftPos + (GuiWidth - 8.f) * k - typesW,
            topPos + 18.f * k,
            std::move(typesText),
            typesCol,
            k,
            false
        );

        std::string invLabel = getI18n().get("container.inventory", {});
        if (invLabel.empty() || invLabel == "container.inventory") {
            invLabel = locale.starts_with("zh") ? "物品栏" : "Inventory";
        }
        drawTextScaled(context, font, leftPos + 8.f * k, topPos + 100.f * k, std::move(invLabel), TitleGray, k, false);

        for (auto const& c : countLabels) {
            float const w = static_cast<float>(context.getLineLength(font, c.text, c.scale, false));
            drawTextScaled(context, font, c.rightX - w, c.y, c.text, White, c.scale, true);
        }
    }
    context.flushText(0, std::nullopt);

    // 7. Cursor stack + count following pointer (drawn on top of slots)
    int const cursorDisplayCount = std::max(0, openedCursor.count - totalDragPlaced);
    if (!openedCursor.empty && !openedCursorStack.isNull() && cursorDisplayCount > 0) {
        float const cx = pointer.x - 8.f * k;
        float const cy = pointer.y - 8.f * k;
        renderItemOps({{&openedCursorStack, cx, cy, k}}, 250.f);
        if (openedCursorStack.isDamaged()) {
            if (Item const* itemDef = openedCursorStack.mItem.get()) {
                int const maxDmg = static_cast<int>(itemDef->getMaxDamage());
                int const dmg    = static_cast<int>(openedCursorStack.getDamageValue());
                if (maxDmg > 0) {
                    float const frac =
                        std::clamp(static_cast<float>(maxDmg - dmg) / static_cast<float>(maxDmg), 0.f, 1.f);
                    float const w  = std::clamp(std::ceil(13.0f * frac), 0.f, 13.0f);
                    float const h6 = frac * 2.0f;
                    fillRect(context, {cx + 2.f * k, cy + 13.f * k, 13.f * k, 2.f * k}, Black, 1.f);
                    if (w > 0.f) {
                        fillRect(
                            context,
                            {cx + 2.f * k, cy + 13.f * k, w * k, 1.f * k},
                            mce::Color{std::clamp(2.0f - h6, 0.f, 1.f), std::clamp(h6, 0.f, 1.f), 0.f, 1.f},
                            1.f
                        );
                    }
                    context.flushImages(White, 1.f, HashedString{"ui_fillColor"});
                }
            }
        }
        if (cursorDisplayCount > 1) {
            std::string const cnt   = std::to_string(cursorDisplayCount);
            float const       scale = 0.85f * k;
            float const       w     = static_cast<float>(context.getLineLength(font, cnt, scale, false));
            drawTextScaled(context, font, cx + 17.f * k - w, cy + 9.f * k, cnt, White, scale, true);
            context.flushText(0, std::nullopt);
        }
    }

    // 8. Hover tooltips (only when cursor is empty, matching Java AmmoStorageScreen)
    if (!openedCursor.empty) return;

    Rect const statusRect = S(8.f, 17.f, 160.f, 21.f);
    if (statusRect.contains(pointer.x, pointer.y)) {
        int64_t const freeStacks = std::max<int64_t>(0, static_cast<int64_t>(openedCapacityStacks) - openedUsedStacks);
        std::vector<std::string> tip{
            formatArgs(
                tr(*packs, "gui.tacz.ammo_storage.capacity_detail", locale),
                {std::to_string(openedUsedStacks), std::to_string(openedCapacityStacks)}
            ),
            formatArgs(tr(*packs, "gui.tacz.ammo_storage.free_capacity", locale), {std::to_string(freeStacks)}),
        };
        hud::drawTooltip(context, font, tip, pointer.x, pointer.y, size.x, size.y, 1.f, {}, false, hud::TooltipSurface::Refit);
    } else if (hoveredVirtual >= 0 && hoveredVirtual < static_cast<int>(openedEntries.size())) {
        auto const&       entry = openedEntries[static_cast<size_t>(hoveredVirtual)];
        pack::RichTooltip rich;
        if (auto ammoId = pack::ResourceId::parse(entry.wire.ammoId)) {
            auto built = pack::buildItemTooltip(*packs, {pack::ItemKind::Ammo, *ammoId}, locale);
            rich       = std::move(built.rich);
        } else if (!entry.sample.isNull()) {
            rich.lines.push_back(pack::TooltipLine{entry.sample.getHoverName(), 0.f, 0.f});
        } else {
            rich.lines.push_back(pack::TooltipLine{entry.wire.ammoId, 0.f, 0.f});
        }
        rich.lines.push_back(pack::TooltipLine{
            "§7" + formatArgs(tr(*packs, "gui.tacz.ammo_storage.count", locale), {std::to_string(entry.wire.count)})
                + "§r",
            4.f,
            0.f,
        });
        std::string const remPrefix = entry.wire.remainingCapacity == 0 ? "§c" : "§7";
        rich.lines.push_back(pack::TooltipLine{
            remPrefix
                + formatArgs(
                    tr(*packs, "gui.tacz.ammo_storage.remaining", locale),
                    {std::to_string(entry.wire.remainingCapacity)}
                )
                + "§r",
            0.f,
            0.f,
        });
        hud::drawRichTooltip(
            context,
            font,
            rich,
            pointer.x,
            pointer.y,
            size.x,
            size.y,
            1.f,
            entry.wire.ammoId,
            hud::TooltipSurface::Refit
        );
    } else if (hoveredPlayer >= 0 && hoveredPlayerStack && !hoveredPlayerStack->isNull()) {
        auto const&       stack    = *hoveredPlayerStack;
        std::string const typeName = stack.getTypeName();
        auto const        ident =
            (!nbt::isAmmoBoxItem(stack) && !pack::customBlockTitlePrefix(typeName))
                ? nbt::readItemIdentity(stack)
                : std::nullopt;
        if (ident) {
            if (ident->kind == pack::ItemKind::Attachment) {
                auto att = pack::buildAttachmentTooltip(*packs, ident->id, locale);
                hud::drawAttachmentTooltip(
                    context,
                    font,
                    att,
                    pointer.x,
                    pointer.y,
                    size.x,
                    size.y,
                    1.f,
                    ident->id.toString(),
                    shooter::tooltipShiftHeld(),
                    hud::TooltipSurface::Refit
                );
            } else {
                auto built = pack::buildItemTooltip(*packs, *ident, locale);
                hud::drawRichTooltip(
                    context,
                    font,
                    built.rich,
                    pointer.x,
                    pointer.y,
                    size.x,
                    size.y,
                    1.f,
                    ident->id.toString(),
                    hud::TooltipSurface::Refit
                );
            }
        } else {
            bool handledCustomBlock = false;
            if (nbt::isAmmoBoxItem(stack)) {
                if (auto box = nbt::readAmmoBox(stack)) {
                    auto const                lore = stack.getCustomLore();
                    pack::AmmoBoxTooltipInput input;
                    input.level                = box->level;
                    input.creative             = box->creative;
                    input.allTypeCreative      = box->allTypeCreative;
                    if (!model::ammobox::isEmptyAmmoId(box->ammoId)) {
                        input.ammoId = pack::ResourceId::parse(box->ammoId);
                    }
                    input.ammoCount            = box->ammoCount;
                    input.color                = box->color;
                    auto custom                = stack.getCustomName();
                    if (!custom.empty() && stack.mUserData && stack.mUserData->contains("TaczAutoName", Tag::String)
                        && custom == static_cast<std::string const&>((*stack.mUserData)["TaczAutoName"])) {
                        custom.clear();
                    }
                    input.customName           = std::move(custom);
                    input.lore                 = lore;
                    input.showAdvancedColorHex = hitboxdebug::lamiumItemDetailsEnabled();
                    auto built                 = pack::buildAmmoBoxTooltip(*packs, locale, input);
                    if (!built.rich.empty()) {
                        hud::drawRichTooltip(
                            context,
                            font,
                            built.rich,
                            pointer.x,
                            pointer.y,
                            size.x,
                            size.y,
                            1.f,
                            typeName,
                            hud::TooltipSurface::Refit
                        );
                        handledCustomBlock = true;
                    }
                }
            } else if (pack::customBlockTitlePrefix(typeName)) {
                auto const                    lore = stack.getCustomLore();
                pack::CustomBlockTooltipInput input;
                auto                          custom = stack.getCustomName();
                if (!custom.empty() && stack.mUserData && stack.mUserData->contains("TaczAutoName", Tag::String)
                    && custom == static_cast<std::string const&>((*stack.mUserData)["TaczAutoName"])) {
                    custom.clear();
                }
                input.customName           = std::move(custom);
                input.lore                 = lore;
                input.showAdvancedColorHex = hitboxdebug::lamiumItemDetailsEnabled();
                if (stack.mUserData) {
                    if (stack.mUserData->contains("TaczPegboardColor", Tag::Int)) {
                        input.pegboardColor =
                            pack::tooltipTagInteger((*stack.mUserData)["TaczPegboardColor"].get<IntTag>());
                    }
                    if (stack.mUserData->contains("TaczAmmoStorage", Tag::String)) {
                        input.ammoStorageJson =
                            static_cast<std::string const&>((*stack.mUserData)["TaczAmmoStorage"]);
                    }
                }
                if (auto built = pack::buildCustomBlockTooltip(*packs, typeName, locale, input)) {
                    if (!built->rich.empty()) {
                        hud::drawRichTooltip(
                            context,
                            font,
                            built->rich,
                            pointer.x,
                            pointer.y,
                            size.x,
                            size.y,
                            1.f,
                            typeName,
                            hud::TooltipSurface::Refit
                        );
                        handledCustomBlock = true;
                    }
                }
            } else if (auto blockId = nbt::resolvedBlockId(stack)) {
                auto custom = stack.getCustomName();
                if (!custom.empty() && stack.mUserData && stack.mUserData->contains("TaczAutoName", Tag::String)
                    && custom == static_cast<std::string const&>((*stack.mUserData)["TaczAutoName"])) {
                    custom.clear();
                }
                auto rich = pack::buildPackBlockRichTooltip(*packs, *blockId, locale, custom, stack.getCustomLore());
                if (!rich.empty()) {
                    hud::drawRichTooltip(
                        context,
                        font,
                        rich,
                        pointer.x,
                        pointer.y,
                        size.x,
                        size.y,
                        1.f,
                        blockId->toString(),
                        hud::TooltipSurface::Refit
                    );
                    handledCustomBlock = true;
                }
            }
            if (!handledCustomBlock) {
                if (auto* level = client->getLevel()) {
                    auto const hoverStr = stack.getFormattedHovertext(*level, false).mUnredactedString;
                    auto       lines    = pack::tooltipLines(hoverStr);
                    if (lines.empty()) lines.push_back(stack.getHoverName());
                    hud::drawTooltip(
                        context,
                        font,
                        lines,
                        pointer.x,
                        pointer.y,
                        size.x,
                        size.y,
                        1.f,
                        {},
                        false,
                        hud::TooltipSurface::Refit
                    );
                } else {
                    std::vector<std::string> tip{stack.getHoverName()};
                    hud::drawTooltip(
                        context,
                        font,
                        tip,
                        pointer.x,
                        pointer.y,
                        size.x,
                        size.y,
                        1.f,
                        {},
                        false,
                        hud::TooltipSurface::Refit
                    );
                }
            }
        }
    }
}

void onModalPopped() {
    std::lock_guard lock(mutex);
    if (!scene) return;
    sendClosePacket();
    logger().info("[ammo-storage] closed containerId={}", openedContainerId);
    clearState();
}

std::string localizedAmmoStorageTitle() {
    auto const packs  = TaczMod::getInstance().gunPacksSnapshot();
    auto const locale = currentLocale();
    if (packs) {
        std::string t = tr(*packs, "gui.tacz.ammo_storage.title", locale);
        if (!t.empty() && t != "gui.tacz.ammo_storage.title") return t;
    }
    return locale.starts_with("zh") ? "弹药存储" : "Ammo Storage";
}

std::optional<int> resolveHybridPlayerSlot(std::string_view collectionName, int index) {
    if (collectionName == "hotbar_items") {
        if (index >= 0 && index < 9) return index;
        return std::nullopt;
    }
    if (collectionName == "inventory_items") {
        if (index >= 0 && index < 27) return 9 + index;
        return std::nullopt;
    }
    if (collectionName == "combined_hotbar_and_inventory_items") {
        if (index >= 0 && index < 36) return index;
        return std::nullopt;
    }
    return std::nullopt;
}

using HandleContainerOpenFn = void (LegacyClientNetworkHandler::*)(NetworkIdentifier const&, ContainerOpenPacket const&);
using CreateSceneFn         = std::shared_ptr<UIScene> (SceneFactory::*)(std::string const&, std::shared_ptr<ScreenController>);
using AutoPlaceFn           = void (ContainerScreenController::*)(int, std::string const&, int);
static_assert(std::is_same_v<decltype(static_cast<HandleContainerOpenFn>(&LegacyClientNetworkHandler::$handle)), HandleContainerOpenFn>);
static_assert(std::is_same_v<decltype(&SceneFactory::createUIScene), CreateSceneFn>);
static_assert(std::is_same_v<decltype(&ContainerScreenController::_handleAutoPlace), AutoPlaceFn>);

bool hydratePendingHybridOpenLocked(IClientInstance& ci) {
    if (!pendingHybridOpen) {
        return openedContainerId > 0 && client != nullptr && openedPlayer != nullptr;
    }
    if (scene || modal::isOpen()) return false;
    auto* player = ci.getLocalPlayer();
    if (!player || !player->isAlive() || player->isDead() || player->isSpectator()) return false;

    auto p = std::move(pendingHybridOpen->packet);
    pendingHybridOpen.reset();

    client               = &ci;
    openedPlayer         = player;
    openedX              = p.x;
    openedY              = p.y;
    openedZ              = p.z;
    openedBlockName      = std::move(p.blockName);
    openedContainerId    = p.containerId;
    openedCapacityStacks = p.capacityStacks;
    openedUsedStacks     = p.usedStacks;
    setEntries(p.entries);
    setCursor(p.cursor);
    closing               = false;
    closePacketSent       = false;
    pendingClick.reset();
    pendingMouseEvents.clear();
    dragState             = {};
    dragCancelNextUpLeft  = false;
    dragCancelNextUpRight = false;
    shiftDragActive       = false;
    shiftDraggedPlayerSlots.clear();
    shiftDraggedVirtualCells.clear();
    lastLeftClickPlayerSlot = -1;

    inputhandoff::releaseVanilla(MouseAction::ActionRight);
    player->stopUsingItem();
    return true;
}

LL_TYPE_INSTANCE_HOOK(
    HybridContainerOpenHook,
    ll::memory::HookPriority::Normal,
    LegacyClientNetworkHandler,
    static_cast<HandleContainerOpenFn>(&LegacyClientNetworkHandler::$handle),
    void,
    NetworkIdentifier const&   source,
    ContainerOpenPacket const& packet
) {
    struct RedirectScope {
        bool& flag;
        bool  prev;
        RedirectScope(bool& f, bool enableRedirect) : flag(f), prev(f) {
            if (enableRedirect) flag = true;
        }
        ~RedirectScope() { flag = prev; }
    };
    bool shouldRedirect = false;
    if (packet.mType == SharedTypes::Legacy::ContainerType::Inventory) {
        std::lock_guard lock(mutex);
        if (hybridPending && openedContainerId > 0) {
            auto const elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - hybridPendingAt).count();
            if (elapsed <= 2000) {
                if (auto ci = ll::service::getClientInstance();
                    ci && shooter::ownsClient(&*ci) && hydratePendingHybridOpenLocked(*ci)) {
                    shouldRedirect = true;
                    logger().info(
                        "[ammo-storage] HybridContainerOpenHook redirecting Inventory packet cid={} nativeCid={}",
                        openedContainerId,
                        static_cast<int>(packet.mContainerId)
                    );
                }
            } else {
                hybridPending = false;
                pendingHybridOpen.reset();
            }
        }
    }
    RedirectScope const scope(redirectNextInventoryToAmmoStorage, shouldRedirect);
    origin(source, packet);
}

LL_TYPE_INSTANCE_HOOK(
    CreateAmmoStorageSceneHook,
    ll::memory::HookPriority::Normal,
    SceneFactory,
    &SceneFactory::createUIScene,
    std::shared_ptr<UIScene>,
    std::string const&                screenName,
    std::shared_ptr<ScreenController> controller
) {
    bool const isInvScreen = screenName.find("inventory_screen") != std::string::npos;
    bool       hijack      = false;
    bool       logName     = false;
    if (isInvScreen && redirectNextInventoryToAmmoStorage) {
        redirectNextInventoryToAmmoStorage = false;
        hijack                             = true;
        logName                            = true;
    } else if (isInvScreen) {
        std::lock_guard lock(mutex);
        if (hybridPending && openedContainerId > 0) {
            auto const elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - hybridPendingAt).count();
            if (elapsed <= 500) {
                if (auto ci = ll::service::getClientInstance(); ci && shooter::ownsClient(&*ci)) {
                    hijack = hydratePendingHybridOpenLocked(*ci);
                }
            }
            logName = true;
        }
    } else {
        std::lock_guard lock(mutex);
        if (hybridPending && openedContainerId > 0) {
            logName = true;
        }
    }
    if (logName) {
        logger().info("[ammo-storage] createUIScene during hybridPending: screenName='{}' hijack={}", screenName, hijack);
    }
    if (!hijack) {
        return origin(screenName, std::move(controller));
    }

    if (controller) {
        std::string const title = localizedAmmoStorageTitle();
        controller->bindString(
            StringHash{"#tacz_ammo_storage_title"},
            [title]() { return title; },
            []() { return true; }
        );
    }
    auto uiScene = origin("tacz_ammo_storage.tacz_ammo_storage_screen", controller);
    std::string rootName;
    if (uiScene && uiScene->mScreenView && uiScene->mScreenView->mVisualTree) {
        rootName = *uiScene->mScreenView->mVisualTree->mRootControlName;
    }
    bool const ok = uiScene && uiScene->mScreenView;
    logger().info(
        "[ammo-storage] redirected '{}' -> tacz_ammo_storage_screen ok={} root='{}'",
        screenName,
        ok,
        rootName
    );
    if (ok) {
        std::lock_guard lock(mutex);
        hybridScene       = uiScene;
        hybridPending     = false;
        hybridWasOpen     = true;
        hybridSeenOnTop   = false;
        hybridOpenedAt    = Clock::now();
        hybridUserClosing = false;
        logger().info(
            "[ammo-storage] hybrid native container opened screen={} block={} cid={} pos=({},{},{})",
            screenName,
            openedBlockName,
            openedContainerId,
            openedX,
            openedY,
            openedZ
        );
    } else {
        std::lock_guard lock(mutex);
        hybridPending            = false;
        pendingHybridOpen.reset();
        hybridDisabledForSession = true;
        if (net::AmmoStorageClosePacket::canSendToServer()) {
            net::AmmoStorageClosePacket{-2}.sendToServer();
        }
    }
    return uiScene;
}

LL_TYPE_INSTANCE_HOOK(
    AutoPlaceHook,
    ll::memory::HookPriority::Normal,
    ContainerScreenController,
    &ContainerScreenController::_handleAutoPlace,
    void,
    int                amount,
    std::string const& collectionName,
    int                index
) {
    {
        std::lock_guard lock(mutex);
        if (hybridActive()) {
            if (auto pSlot = resolveHybridPlayerSlot(collectionName, index)) {
                ItemStack const& st = this->_getItemStack(collectionName, index);
                if (!st.isNull() && nbt::readAmmoId(st)) {
                    sendClickAction(-1, static_cast<uint8_t>(net::AmmoStorageClickAction::PlayerQuickMove), *pSlot);
                    return;
                }
            }
        }
    }
    origin(amount, collectionName, index);
}

void renderHybridTopHalf(
    MinecraftUIRenderContext& context,
    ScreenView&               view,
    std::optional<glm::vec2>  controlOrigin = std::nullopt
) {
    glm::vec2 const size    = view.mSize;
    glm::vec2 const pointer = view.mPointerLocationPrevious;
    auto            fontRepo = context.mClient.getMinecraftGame_DEPRECATED().getFontRepository();
    auto            fontPtr  = bitmapFont(*fontRepo);
    if (!fontPtr) return;
    auto& font = *fontPtr;

    auto const packs  = TaczMod::getInstance().gunPacksSnapshot();
    auto const locale = currentLocale();

    float const k       = 1.f;
    float const leftPos = (controlOrigin && std::isfinite(controlOrigin->x) && controlOrigin->x >= 0.f)
                            ? std::floor(controlOrigin->x)
                            : std::floor((size.x - GuiWidth) * 0.5f);
    float const topPos  = (controlOrigin && std::isfinite(controlOrigin->y) && controlOrigin->y >= 0.f)
                            ? std::floor(controlOrigin->y)
                            : std::floor((size.y - GuiHeight) * 0.5f);
    lastGuiScaleK       = k;
    lastLeftPos         = leftPos;
    lastTopPos          = topPos;
    auto S              = [&](float ox, float oy, float w, float h) -> Rect { return scaledRect(leftPos, topPos, k, ox, oy, w, h); };

    mce::Color const White{1.f, 1.f, 1.f, 1.f};
    mce::Color const TitleGray = colorHex(0x404040);

    // 1. Capacity fill bar
    double const fullness = openedCapacityStacks <= 0
                              ? 0.0
                              : std::min(1.0, static_cast<double>(openedUsedStacks) / static_cast<double>(openedCapacityStacks));
    uint32_t const barRgb = as::fillColorRgb(openedUsedStacks, openedCapacityStacks);
    fillRect(context, S(8.f, 31.f, 160.f, 6.f), colorHex(0x373737), 1.f);
    fillRect(context, S(9.f, 32.f, 158.f, 4.f), colorHex(0x777777), 1.f);
    float const fillW = static_cast<float>(std::llround(158.0 * fullness));
    if (fillW > 0.f) {
        fillRect(context, S(9.f, 32.f, fillW, 4.f), colorHex(barRgb), 1.f);
    }

    // 2. Virtual ammo cells + hover highlight
    struct HybridGuiItem {
        ItemStack const* stack = nullptr;
        float            x = 0, y = 0;
    };
    struct HybridCountLabel {
        float       rightX = 0, y = 0;
        std::string text;
    };
    std::vector<HybridGuiItem>    items;
    std::vector<HybridCountLabel> labels;
    int                           hoveredVirtual = -1;
    for (int cell = 0; cell < StorageSlots; ++cell) {
        int const  col   = cell % StorageCols;
        int const  row   = cell / StorageCols;
        Rect const slotR = S(InventoryX + static_cast<float>(col) * 18.f, StorageY + static_cast<float>(row) * 18.f, 16.f, 16.f);
        if (cell < static_cast<int>(openedEntries.size())) {
            auto const& entry = openedEntries[static_cast<size_t>(cell)];
            if (!entry.sample.isNull()) items.push_back({&entry.sample, slotR.x, slotR.y});
            labels.push_back({slotR.x + 17.f, slotR.y + 11.f, as::AmmoStorageState::formatCompactCount(entry.wire.count)});
        }
        if (slotR.contains(pointer.x, pointer.y)) {
            hoveredVirtual = cell;
            fillRect(context, slotR, White, 0.45f);
        }
    }
    lastHoveredVirtual = hoveredVirtual;
    lastHoveredPlayer  = -1;
    context.flushImages(White, 1.f, HashedString{"ui_fillColor"});

    // 3. Draw virtual ammo item icons
    if (!items.empty()) {
        BaseActorRenderContext barc(
            context.mScreenContext,
            context.mClient,
            context.mClient.getMinecraftGame_DEPRECATED()
        );
        for (auto const& op : items) {
            if (op.stack && !op.stack->isNull()) {
                barc.mItemRenderer.renderGuiItemNew(barc, *op.stack, 0, op.x, op.y, false, 1.f, 1.f, 1.f, 0);
            }
        }
    }

    // 4. Capacity & count labels
    {
        std::string capText = formatArgs(
            tr(*packs, "gui.tacz.ammo_storage.capacity", locale),
            {std::to_string(openedUsedStacks), std::to_string(openedCapacityStacks)}
        );
        drawTextScaled(context, font, leftPos + 8.f, topPos + 18.f, std::move(capText), TitleGray, 1.f, false);

        std::string typesText = formatArgs(
            tr(*packs, "gui.tacz.ammo_storage.types", locale),
            {std::to_string(openedEntries.size()), std::to_string(StorageSlots)}
        );
        float const      typesW = static_cast<float>(context.getLineLength(font, typesText, 1.f, false));
        mce::Color const typesCol =
            static_cast<int>(openedEntries.size()) >= StorageSlots ? colorHex(0xAA3030) : TitleGray;
        drawTextScaled(context, font, leftPos + (GuiWidth - 8.f) - typesW, topPos + 18.f, std::move(typesText), typesCol, 1.f, false);

        for (auto const& c : labels) {
            float const w = static_cast<float>(context.getLineLength(font, c.text, 0.666f, false));
            drawTextScaled(context, font, c.rightX - w, c.y, c.text, White, 0.666f, true);
        }
    }
    context.flushText(0, std::nullopt);
}

LL_TYPE_INSTANCE_HOOK(
    HybridTopOverlayRenderHook,
    ll::memory::HookPriority::Normal,
    GradientRenderer,
    &GradientRenderer::$render,
    void,
    MinecraftUIRenderContext& context,
    IClientInstance&          ci,
    UIControl&                owner,
    int                       pass
) {
    {
        std::lock_guard lock(mutex);
        if (pass == 0 && hybridWasOpen && client && &ci == client && owner.mName.get() == "tacz_ammo_storage_top_overlay") {
            auto hs = hybridScene.lock();
            if (hs && hs->mScreenView
                && reinterpret_cast<AbstractScene const*>(&context.mCurrentScene)
                       == reinterpret_cast<AbstractScene const*>(hs.get())) {
                if (owner.mCachedPositionDirty) owner._setCachedPosition();
                glm::vec2 const          originPos = owner.mCachedPosition.get();
                glm::vec2 const          ownerSize = owner.mSize.get();
                std::optional<glm::vec2> validOrigin;
                if (std::isfinite(originPos.x) && std::isfinite(originPos.y) && ownerSize.x >= 100.f) {
                    validOrigin = originPos;
                }
                renderHybridTopHalf(context, *hs->mScreenView, validOrigin);
                hybridTopHalfRenderedThisFrame = true;
                return;
            }
        }
    }
    origin(context, ci, owner, pass);
}

void renderHybridOverlay(ll::event::AfterUIRenderEvent& event) {
    auto&     context = event.uiRenderContext();
    auto&     view    = event.screenView();
    glm::vec2 size    = view.mSize;
    if (!client) return;
    inverseScale      = client->getGuiData()->mInvGuiScale;
    glm::vec2 pointer = view.mPointerLocationPrevious;

    auto* player = client->getLocalPlayer();
    bool  closeHybrid = !player || player != openedPlayer || !player->isAlive() || player->isDead() || player->isSpectator();
    if (!closeHybrid) {
        auto const&  p  = player->getPosition();
        double const dx = static_cast<double>(p.x) - (static_cast<double>(openedX) + 0.5);
        double const dy = static_cast<double>(p.y) - (static_cast<double>(openedY) + 0.5);
        double const dz = static_cast<double>(p.z) - (static_cast<double>(openedZ) + 0.5);
        if (dx * dx + dy * dy + dz * dz > gun::workbench::MaxInteractDistance * gun::workbench::MaxInteractDistance) {
            closeHybrid = true;
        } else {
            auto const& block = player->getDimensionBlockSource().getBlock({openedX, openedY, openedZ});
            if (!model::blocks::isAmmoStorageBlockName(block.getTypeName())) {
                closeHybrid = true;
            }
        }
    }
    if (closeHybrid) {
        hybridUserClosing = true;
        sendClosePacket();
        modal::sceneStack(*client)->schedulePopScreen(1);
        return;
    }

    float const k       = 1.f;
    float const leftPos = lastLeftPos > 0.f ? lastLeftPos : std::floor((size.x - GuiWidth) * 0.5f);
    float const topPos  = lastTopPos > 0.f ? lastTopPos : std::floor((size.y - GuiHeight) * 0.5f);
    lastGuiScaleK       = k;
    lastLeftPos         = leftPos;
    lastTopPos          = topPos;
    auto S              = [&](float ox, float oy, float w, float h) -> Rect { return scaledRect(leftPos, topPos, k, ox, oy, w, h); };

    if (auto click = std::exchange(pendingClick, std::nullopt); click) {
        int const cell = hitTestVirtualCell(click->x, click->y, leftPos, topPos, k);
        if (cell >= 0) {
            int32_t const entryId =
                cell < static_cast<int>(openedEntries.size()) ? openedEntries[static_cast<size_t>(cell)].wire.id : -1;
            uint8_t const action = click->shift
                                     ? static_cast<uint8_t>(net::AmmoStorageClickAction::QuickMove)
                                     : (click->isRight
                                            ? static_cast<uint8_t>(net::AmmoStorageClickAction::PickupHalf)
                                            : static_cast<uint8_t>(net::AmmoStorageClickAction::Pickup));
            sendClickAction(entryId, action, -1);
        }
    }

    if (!std::exchange(hybridTopHalfRenderedThisFrame, false)) {
        renderHybridTopHalf(context, view);
    }

    // Vanilla inventory_selected_icon renders the held cursor item in ScreenView above layer 16;
    // avoid drawing a duplicate cursor item and only suppress virtual cell tooltips while carrying.
    ItemStack const nativeCursor(
        player->mPlayerUIContainer->getItem(static_cast<int>(PlayerUISlot::CursorSelected))
    );
    if (!nativeCursor.isNull()) return;

    auto fontRepo = context.mClient.getMinecraftGame_DEPRECATED().getFontRepository();
    auto fontPtr  = bitmapFont(*fontRepo);
    if (!fontPtr) return;
    auto& font = *fontPtr;

    auto const packs  = TaczMod::getInstance().gunPacksSnapshot();
    auto const locale = currentLocale();

    // 6. Virtual cell / status bar hover tooltips when cursor is empty
    int const  hoveredVirtual = lastHoveredVirtual;
    Rect const statusRect     = S(8.f, 17.f, 160.f, 21.f);
    if (statusRect.contains(pointer.x, pointer.y)) {
        int64_t const freeStacks = std::max<int64_t>(0, static_cast<int64_t>(openedCapacityStacks) - openedUsedStacks);
        std::vector<std::string> tip{
            formatArgs(
                tr(*packs, "gui.tacz.ammo_storage.capacity_detail", locale),
                {std::to_string(openedUsedStacks), std::to_string(openedCapacityStacks)}
            ),
            formatArgs(tr(*packs, "gui.tacz.ammo_storage.free_capacity", locale), {std::to_string(freeStacks)}),
        };
        hud::drawTooltip(context, font, tip, pointer.x, pointer.y, size.x, size.y, 1.f, {}, false, hud::TooltipSurface::Refit);
    } else if (hoveredVirtual >= 0 && hoveredVirtual < static_cast<int>(openedEntries.size())) {
        auto const&       entry = openedEntries[static_cast<size_t>(hoveredVirtual)];
        pack::RichTooltip rich;
        if (auto ammoId = pack::ResourceId::parse(entry.wire.ammoId)) {
            auto built = pack::buildItemTooltip(*packs, {pack::ItemKind::Ammo, *ammoId}, locale);
            rich       = std::move(built.rich);
        } else if (!entry.sample.isNull()) {
            rich.lines.push_back(pack::TooltipLine{entry.sample.getHoverName(), 0.f, 0.f});
        } else {
            rich.lines.push_back(pack::TooltipLine{entry.wire.ammoId, 0.f, 0.f});
        }
        rich.lines.push_back(pack::TooltipLine{
            "§7" + formatArgs(tr(*packs, "gui.tacz.ammo_storage.count", locale), {std::to_string(entry.wire.count)})
                + "§r",
            4.f,
            0.f,
        });
        std::string const remPrefix = entry.wire.remainingCapacity == 0 ? "§c" : "§7";
        rich.lines.push_back(pack::TooltipLine{
            remPrefix
                + formatArgs(
                    tr(*packs, "gui.tacz.ammo_storage.remaining", locale),
                    {std::to_string(entry.wire.remainingCapacity)}
                )
                + "§r",
            0.f,
            0.f,
        });
        hud::drawRichTooltip(
            context,
            font,
            rich,
            pointer.x,
            pointer.y,
            size.x,
            size.y,
            1.f,
            entry.wire.ammoId,
            hud::TooltipSurface::Refit
        );
    }
}

void triggerHybridFallback(std::string_view reason) {
    logger().warn(
        "[ammo-storage] hybrid native container fallback (reason={}); switching to custom AmmoStorageScreen",
        reason
    );
    hybridDisabledForSession = true;
    hybridPending            = false;
    pendingHybridOpen.reset();
    hybridWasOpen            = false;
    hybridSeenOnTop          = false;
    hybridScene.reset();
    if (net::AmmoStorageClosePacket::canSendToServer()) {
        net::AmmoStorageClosePacket{-2}.sendToServer();
    }
    if (client && client->getLocalPlayer() && modal::ready() && !scene && !modal::isOpen()) {
        scene = modal::open(*client, {onModalPopped});
        if (!scene) {
            logger().warn("[ammo-storage] fallback modal::open failed");
            clearState();
        }
    }
}

void openScreen(
    int32_t                                       bx,
    int32_t                                       by,
    int32_t                                       bz,
    std::string const&                            blockName,
    int32_t                                       cid,
    int32_t                                       capStacks,
    int64_t                                       usedStacks,
    std::vector<net::AmmoStorageWireEntry> const& entries,
    net::AmmoStorageCursorWire const&             cursor
) {
    auto ci = ll::service::getClientInstance();
    if (!ci || !shooter::ownsClient(&*ci)) return;
    auto* player = ci->getLocalPlayer();
    if (!player || !player->isAlive() || player->isDead() || player->isSpectator()) return;
    if (!ci->getScreenName().starts_with("hud_screen")) return;

    std::lock_guard lock(mutex);
    if (!modal::ready() || scene || modal::isOpen()) return;

    clearState();
    client               = &*ci;
    openedPlayer         = player;
    openedX              = bx;
    openedY              = by;
    openedZ              = bz;
    openedBlockName      = blockName;
    openedContainerId    = cid;
    openedCapacityStacks = capStacks;
    openedUsedStacks     = usedStacks;
    setEntries(entries);
    setCursor(cursor);

    inputhandoff::releaseVanilla(MouseAction::ActionRight);
    player->stopUsingItem();

    if (!hybridDisabledForSession && hybridHooksReady) {
        hybridPending   = true;
        hybridPendingAt = Clock::now();
        logger().info(
            "[ammo-storage] hybrid pending block={} cid={} pos=({},{},{}) cap={} used={} entries={}",
            openedBlockName,
            openedContainerId,
            openedX,
            openedY,
            openedZ,
            openedCapacityStacks,
            openedUsedStacks,
            openedEntries.size()
        );
        return;
    }

    if (hybridDisabledForSession && net::AmmoStorageClosePacket::canSendToServer()) {
        net::AmmoStorageClosePacket{-2}.sendToServer();
    }
    scene = modal::open(*ci, {onModalPopped});
    if (!scene) {
        logger().warn("[ammo-storage] modal::open returned null");
        clearState();
        return;
    }
    logger().info(
        "[ammo-storage] opened block={} cid={} pos=({},{},{}) cap={} used={} entries={}",
        openedBlockName,
        openedContainerId,
        openedX,
        openedY,
        openedZ,
        openedCapacityStacks,
        openedUsedStacks,
        openedEntries.size()
    );
}

class AmmoStorageOpenHandler final
: public ll::network::PacketHandlerBase<AmmoStorageOpenHandler, net::AmmoStorageOpenPacket> {
public:
    void handlePacket(
        NetworkIdentifier const&,
        NetEventCallback&,
        ll::network::PacketSide,
        net::AmmoStorageOpenPacket const& packet
    ) const {
        if (!shooter::worldToken()) return;
        {
            std::lock_guard lock(mutex);
            if (!hybridDisabledForSession && hybridHooksReady) {
                hybridScene.reset();
                hybridWasOpen     = false;
                hybridSeenOnTop   = false;
                hybridUserClosing = false;
                pendingHybridOpen = PendingHybridOpen{packet, Clock::now()};
                hybridPending     = true;
                hybridPendingAt   = Clock::now();
                openedContainerId = packet.containerId;
                logger().info(
                    "[ammo-storage] armed hybridPending synchronously cid={} block={} pos=({},{},{})",
                    packet.containerId,
                    packet.blockName,
                    packet.x,
                    packet.y,
                    packet.z
                );
            }
        }
        auto copy = packet;
        ll::thread::ClientThreadExecutor::getDefault().execute([p = std::move(copy)] {
            if (!shooter::worldToken()) return;
            {
                std::lock_guard lock(mutex);
                if (hybridWasOpen && openedContainerId == p.containerId) {
                    openedCapacityStacks = p.capacityStacks;
                    openedUsedStacks     = p.usedStacks;
                    setEntries(p.entries);
                    setCursor(p.cursor);
                    return;
                }
                if (hybridPending && openedContainerId == p.containerId) {
                    if (auto ci = ll::service::getClientInstance(); ci && shooter::ownsClient(&*ci)) {
                        hydratePendingHybridOpenLocked(*ci);
                    }
                    return;
                }
            }
            openScreen(p.x, p.y, p.z, p.blockName, p.containerId, p.capacityStacks, p.usedStacks, p.entries, p.cursor);
        });
    }
};

class AmmoStorageContentsHandler final
: public ll::network::PacketHandlerBase<AmmoStorageContentsHandler, net::AmmoStorageContentsPacket> {
public:
    void handlePacket(
        NetworkIdentifier const&,
        NetEventCallback&,
        ll::network::PacketSide,
        net::AmmoStorageContentsPacket const& packet
    ) const {
        if (shooter::worldToken()) {
            std::lock_guard lock(mutex);
            if (pendingHybridOpen && pendingHybridOpen->packet.containerId == packet.containerId) {
                pendingHybridOpen->packet.capacityStacks = packet.capacityStacks;
                pendingHybridOpen->packet.usedStacks     = packet.usedStacks;
                pendingHybridOpen->packet.entries        = packet.entries;
                pendingHybridOpen->packet.cursor         = packet.cursor;
            }
        }
        auto copy = packet;
        ll::thread::ClientThreadExecutor::getDefault().execute([p = std::move(copy)] {
            if (!shooter::worldToken()) return;
            std::lock_guard lock(mutex);
            if ((!scene && !hybridActive() && !hybridPending && !hybridWasOpen) || openedContainerId != p.containerId) {
                return;
            }
            openedCapacityStacks = p.capacityStacks;
            openedUsedStacks     = p.usedStacks;
            setEntries(p.entries);
            setCursor(p.cursor);
        });
    }
};

} // namespace

void enable() {
    ammobox::enable();
    containerOpenHooked = HybridContainerOpenHook::hook() == 0;
    createSceneHooked   = CreateAmmoStorageSceneHook::hook() == 0;
    autoPlaceHooked     = AutoPlaceHook::hook() == 0;
    topOverlayHooked    = HybridTopOverlayRenderHook::hook() == 0;
    hybridHooksReady    = containerOpenHooked && createSceneHooked && autoPlaceHooked;
    logger().info(
        "[ammo-storage] hybrid hooks containerOpen={} createScene={} autoPlace={} topOverlay={} ready={}",
        containerOpenHooked,
        createSceneHooked,
        autoPlaceHooked,
        topOverlayHooked,
        hybridHooksReady
    );
    auto& bus = ll::event::EventBus::getInstance();

    listeners[0] = bus.emplaceListener<ll::event::BeforeUIRenderEvent>([](ll::event::BeforeUIRenderEvent& event) {
        std::lock_guard lock(mutex);
        if (!scene || !client || &event.uiRenderContext().mClient != client) return;
        if (!ownsTop()) return;
        event.cancel();

        UIScene const& current = event.uiRenderContext().mCurrentScene;
        bool const     ours    = reinterpret_cast<AbstractScene const*>(&current) == scene.get();
        auto const     now     = Clock::now();
        ++renderSeen;
        if (ours) ++renderOurs;
        bool const draw = ours || renderDrawAll;
        if (now - renderWindow >= std::chrono::seconds(1)) {
            renderDrawAll = renderSeen >= RenderFallbackMinCalls && renderOurs == 0;
            renderWindow  = now;
            renderSeen = renderOurs = 0;
        }
        if (draw) render(event);
    });

    listeners[1] = bus.emplaceListener<ll::event::input::MouseInputEvent>([](ll::event::input::MouseInputEvent& event) {
        std::lock_guard lock(mutex);
        if (hybridActive()) {
            auto const btn = event.actionButtonId();
            if (btn == MouseAction::ActionMove && shiftDragActive && inverseScale > 0 && std::isfinite(inverseScale)) {
                bool const shift = ((GetKeyState(VK_LSHIFT) | GetKeyState(VK_RSHIFT)) & 0x8000) != 0;
                if (!shift) {
                    shiftDragActive = false;
                    shiftDraggedVirtualCells.clear();
                } else {
                    float const mx   = event.x() * inverseScale;
                    float const my   = event.y() * inverseScale;
                    int const   cell = hitTestVirtualCell(mx, my, lastLeftPos, lastTopPos, 1.f);
                    if (cell >= 0 && cell < static_cast<int>(openedEntries.size())
                        && std::find(shiftDraggedVirtualCells.begin(), shiftDraggedVirtualCells.end(), cell)
                               == shiftDraggedVirtualCells.end()) {
                        shiftDraggedVirtualCells.push_back(cell);
                        sendClickAction(
                            openedEntries[static_cast<size_t>(cell)].wire.id,
                            static_cast<uint8_t>(net::AmmoStorageClickAction::QuickMove),
                            -1
                        );
                    }
                }
                return;
            }
            if ((btn == MouseAction::ActionLeft || btn == MouseAction::ActionRight) && inverseScale > 0
                && std::isfinite(inverseScale)) {
                float const mx   = event.x() * inverseScale;
                float const my   = event.y() * inverseScale;
                int const   cell = hitTestVirtualCell(mx, my, lastLeftPos, lastTopPos, 1.f);
                if (cell >= 0) {
                    bool const isRight = (btn == MouseAction::ActionRight);
                    bool const shift   = ((GetKeyState(VK_LSHIFT) | GetKeyState(VK_RSHIFT)) & 0x8000) != 0;
                    if (event.buttonData() == MouseAction::DataDown) {
                        if (shift && !isRight) {
                            shiftDragActive = true;
                            shiftDraggedVirtualCells.clear();
                            shiftDraggedVirtualCells.push_back(cell);
                        }
                        pendingClick = Click{mx, my, isRight, shift};
                    } else if (event.buttonData() == MouseAction::DataUp && !isRight && shiftDragActive) {
                        shiftDragActive = false;
                        shiftDraggedVirtualCells.clear();
                    }
                    event.cancel();
                } else if (event.buttonData() == MouseAction::DataUp && ! (btn == MouseAction::ActionRight) && shiftDragActive) {
                    shiftDragActive = false;
                    shiftDraggedVirtualCells.clear();
                }
            }
            return;
        }
        if (!ownsTop()) return;
        auto const btn = event.actionButtonId();
        if (btn == MouseAction::ActionWheel) {
            event.cancel();
            return;
        }
        if (btn == MouseAction::ActionMove) {
            if (inverseScale > 0 && std::isfinite(inverseScale)) {
                float const mx    = event.x() * inverseScale;
                float const my    = event.y() * inverseScale;
                bool const  shift = ((GetKeyState(VK_LSHIFT) | GetKeyState(VK_RSHIFT)) & 0x8000) != 0;
                auto const  now   = Clock::now();
                if (!pendingMouseEvents.empty() && pendingMouseEvents.back().button == MouseAction::ActionMove) {
                    pendingMouseEvents.back() = QueuedMouseEvent{btn, 0, mx, my, shift, now};
                } else {
                    pendingMouseEvents.push_back(QueuedMouseEvent{btn, 0, mx, my, shift, now});
                }
            }
            return;
        }
        if (btn == MouseAction::ActionMoveRelative) {
            return;
        }
        if (btn == MouseAction::ActionLeft || btn == MouseAction::ActionRight) {
            bool const  isRight = (btn == MouseAction::ActionRight);
            bool const  shift   = ((GetKeyState(VK_LSHIFT) | GetKeyState(VK_RSHIFT)) & 0x8000) != 0;
            int8_t const data   = event.buttonData();
            if (inverseScale > 0 && std::isfinite(inverseScale)) {
                float const mx = event.x() * inverseScale;
                float const my = event.y() * inverseScale;
                pendingMouseEvents.push_back(QueuedMouseEvent{btn, data, mx, my, shift, Clock::now()});
            }
            if (data == MouseAction::DataDown) {
                event.cancel();
            } else if (data == MouseAction::DataUp) {
                bool& cancelUp = isRight ? dragCancelNextUpRight : dragCancelNextUpLeft;
                if (cancelUp) {
                    cancelUp = false;
                    event.cancel();
                }
            }
            return;
        }
        if (event.buttonData() != MouseAction::DataUp) event.cancel();
    });

    listeners[2] = bus.emplaceListener<ll::event::input::KeyInputEvent>([](ll::event::input::KeyInputEvent& event) {
        std::lock_guard lock(mutex);
        if (hybridActive()) {
            if (!event.isDown()) return;
            int const key = event.keyCode();
            if (key == VK_ESCAPE || key == 'E') {
                hybridUserClosing = true;
                return;
            }
            if (lastHoveredVirtual >= 0) {
                if (key >= '1' && key <= '9') {
                    event.cancel();
                    int const     hotbarSlot = key - '1';
                    int32_t const entryId    = lastHoveredVirtual < static_cast<int>(openedEntries.size())
                                                 ? openedEntries[static_cast<size_t>(lastHoveredVirtual)].wire.id
                                                 : -1;
                    sendClickAction(
                        entryId,
                        static_cast<uint8_t>(net::AmmoStorageClickAction::HotbarSwap),
                        -1,
                        hotbarSlot
                    );
                    return;
                }
                if (key == 'Q' && lastHoveredVirtual < static_cast<int>(openedEntries.size())) {
                    event.cancel();
                    bool const    ctrl   = ((GetKeyState(VK_LCONTROL) | GetKeyState(VK_RCONTROL)) & 0x8000) != 0;
                    uint8_t const action = static_cast<uint8_t>(
                        ctrl ? net::AmmoStorageClickAction::DropAll : net::AmmoStorageClickAction::DropOne
                    );
                    sendClickAction(openedEntries[static_cast<size_t>(lastHoveredVirtual)].wire.id, action, -1);
                    return;
                }
            }
            return;
        }
        if (!ownsTop()) return;
        int const key = event.keyCode();
        if (!event.isDown()) return;

        if (key == VK_ESCAPE || key == 'E') {
            event.cancel();
            if (!closing) {
                closing = true;
                pendingClick.reset();
                pendingMouseEvents.clear();
                dragState             = {};
                dragCancelNextUpLeft  = false;
                dragCancelNextUpRight = false;
                shiftDragActive       = false;
                shiftDraggedPlayerSlots.clear();
                shiftDraggedVirtualCells.clear();
                sendClosePacket();
                modal::scheduleClose(*client, scene.get());
            }
            return;
        }

        if (key >= '1' && key <= '9') {
            event.cancel();
            int const hotbarSlot = key - '1';
            if (lastHoveredVirtual >= 0) {
                int32_t const entryId = lastHoveredVirtual < static_cast<int>(openedEntries.size())
                                          ? openedEntries[static_cast<size_t>(lastHoveredVirtual)].wire.id
                                          : -1;
                sendClickAction(
                    entryId,
                    static_cast<uint8_t>(net::AmmoStorageClickAction::HotbarSwap),
                    -1,
                    hotbarSlot
                );
            } else if (lastHoveredPlayer >= 0) {
                sendClickAction(
                    -1,
                    static_cast<uint8_t>(net::AmmoStorageClickAction::HotbarSwap),
                    lastHoveredPlayer,
                    hotbarSlot
                );
            }
            return;
        }

        if (key == 'Q') {
            event.cancel();
            bool const    ctrl   = ((GetKeyState(VK_LCONTROL) | GetKeyState(VK_RCONTROL)) & 0x8000) != 0;
            uint8_t const action = static_cast<uint8_t>(
                ctrl ? net::AmmoStorageClickAction::DropAll : net::AmmoStorageClickAction::DropOne
            );
            if (lastHoveredVirtual >= 0 && lastHoveredVirtual < static_cast<int>(openedEntries.size())) {
                int32_t const entryId = openedEntries[static_cast<size_t>(lastHoveredVirtual)].wire.id;
                sendClickAction(entryId, action, -1);
            } else if (lastHoveredPlayer >= 0) {
                sendClickAction(-1, action, lastHoveredPlayer);
            }
            return;
        }
    });

    listeners[3] = bus.emplaceListener<ll::event::ClientExitLevelEvent>([](auto&) {
        std::lock_guard lock(mutex);
        modal::clear(scene.get());
        clearState();
        hybridDisabledForSession = false;
    });

    listeners[4] = bus.emplaceListener<ll::event::AfterUIRenderEvent>([](ll::event::AfterUIRenderEvent& event) {
        std::lock_guard lock(mutex);
        if (hybridPending) {
            auto const elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - hybridPendingAt).count();
            if (elapsed > 450) {
                triggerHybridFallback("timeout");
                return;
            }
        }
        if (hybridWasOpen) {
            auto hs = hybridScene.lock();
            bool const onTop =
                hs && client && modal::sceneStack(*client)->getTopScene() == reinterpret_cast<AbstractScene const*>(hs.get());
            if (!onTop) {
                auto const openMs =
                    std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - hybridOpenedAt).count();
                if (!hybridSeenOnTop) {
                    if (openMs > 600 && !hybridDisabledForSession) {
                        triggerHybridFallback("never-reached-top");
                    }
                    return;
                }
                if (!hybridUserClosing && openMs < 250 && !hybridDisabledForSession) {
                    triggerHybridFallback("closed-early");
                    return;
                }
                sendClosePacket();
                logger().info("[ammo-storage] hybrid native container closed cid={}", openedContainerId);
                clearState();
                return;
            }
            hybridSeenOnTop = true;
            if (reinterpret_cast<AbstractScene const*>(&event.uiRenderContext().mCurrentScene)
                == reinterpret_cast<AbstractScene const*>(hs.get())) {
                renderHybridOverlay(event);
            }
        }
    });
}

void onPackReload() {
    std::lock_guard lock(mutex);
    if (hybridWasOpen || hybridPending) {
        sendClosePacket();
        clearState();
    }
    if (scene && client && !closing) {
        closing = true;
        pendingClick.reset();
        pendingMouseEvents.clear();
        dragState             = {};
        dragCancelNextUpLeft  = false;
        dragCancelNextUpRight = false;
        shiftDragActive       = false;
        shiftDraggedPlayerSlots.clear();
        shiftDraggedVirtualCells.clear();
        sendClosePacket();
        modal::scheduleClose(*client, scene.get());
    }
}

void disable() {
    auto& bus = ll::event::EventBus::getInstance();
    for (auto& listener : listeners) {
        if (listener) bus.removeListener(listener);
        listener = nullptr;
    }
    if (topOverlayHooked) HybridTopOverlayRenderHook::unhook(), topOverlayHooked = false;
    if (autoPlaceHooked) AutoPlaceHook::unhook(), autoPlaceHooked = false;
    if (createSceneHooked) CreateAmmoStorageSceneHook::unhook(), createSceneHooked = false;
    if (containerOpenHooked) HybridContainerOpenHook::unhook(), containerOpenHooked = false;
    hybridHooksReady         = false;
    hybridDisabledForSession = false;
    {
        std::lock_guard lock(mutex);
        if (scene || hybridWasOpen || hybridPending) sendClosePacket();
        modal::clear(scene.get());
        clearState();
    }
    ammobox::disable();
}

} // namespace tacz::client::ammostorage
