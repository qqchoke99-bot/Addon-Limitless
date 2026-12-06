#include "client/ui/GunHud.h"
#include "client/ui/UiImages.h"
#include "client/render/ScopeLensD3D12.h"
#include "client/render/WorkbenchRenderer.h"
#include "model/ScopeLensPass.h"
#include "model/TextShow.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <type_traits>
#include <unordered_map>
#include <vector>
#include <Windows.h>
#include <stb_image.h>
#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"

#include "ll/api/event/render/UIRenderEvent.h"
#include "ll/api/io/Logger.h"
#include "ll/api/thread/ClientThreadExecutor.h"
#include "mc/locale/I18n.h"
#include "mc/locale/Localization.h"
#include "mc/client/game/IClientInstance.h"
#include "mc/client/game/IMinecraftGame.h"
#include "mc/client/options/IOptionRegistry.h"
#include "mc/client/gui/CaretMeasureData.h"
#include "mc/client/gui/Font.h"
#include "mc/client/gui/FontHandle.h"
#include "mc/client/gui/FontRepository.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/gui/TextMeasureData.h"
#include "mc/client/gui/controls/VisualTree.h"
#include "mc/client/gui/screens/ComponentRenderBatch.h"
#include "mc/client/gui/screens/ScreenView.h"
#include "mc/client/input/KeyboardRemappingLayout.h"
#include "mc/client/input/Keymapping.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/deps/input/Keyboard.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/RenderMaterialGroup.h"
#include "mc/client/renderer/actor/ItemRenderer.h"
#include "mc/client/renderer/game/GameRenderer.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/client/renderer/texture/TextureUVCoordinateSet.h"
#include "mc/client/renderer/TextureGroup.h"
#include "mc/client/gui/screens/ScreenContext.h"
#include "mc/client/renderer/Tessellator.h"
#include "mc/common/Globals.h"
#include "mc/common/SharedConstants.h"
#include "mc/deps/minecraft_renderer/framebuilder/FrameBuilder.h"
#include "mc/deps/core/container/Blob.h"
#include "mc/deps/core/file/PathView.h"
#include "mc/deps/core/image/Image.h"
#include "mc/deps/core/image/ImageFormat.h"
#include "mc/deps/core/image/ImageUsage.h"
#include "mc/deps/core/math/AlphaUsage.h"
#include "mc/deps/core/resource/ResourceLocation.h"
#include "mc/deps/core/resource/ResourceFileSystem.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/core_graphics/ImageBuffer.h"
#include "mc/deps/core_graphics/ImageDescription.h"
#include "mc/deps/core_graphics/TextureSetLayerType.h"
#include "mc/deps/core_graphics/enums/TextureFormat.h"
#include "mc/deps/minecraft_renderer/renderer/BedrockTextureData.h"
#include "mc/deps/minecraft_renderer/renderer/MaterialPtr.h"
#include "mc/deps/minecraft_renderer/renderer/Mesh.h"
#include "mc/deps/minecraft_renderer/renderer/TexturePtr.h"
#include "mc/deps/minecraft_renderer/resources/ClientTexture.h"
#include "mc/deps/minecraft_renderer/resources/ServerTexture.h"
#include "mc/deps/renderer/ShaderColor.h"
#include "mc/world/item/ItemStack.h"
#include "client/animation/GunAnimation.h"
#include "client/gameplay/ClientAim.h"
#include "client/gameplay/ClientShooter.h"
#include "client/render/HitboxDebug.h"
#include "client/render/TaczBlockRenderer.h"
#include "client/render/WorkbenchRenderer.h"
#include "client/sound/GunSound.h"
#include "gun/InteractKey.h"
#include "gun/WorkbenchCraft.h"
#include "model/GunHud.h"
#include "model/RenderResourceKey.h"
#include "model/TooltipStyle.h"
#include "mod/TaczMod.h"
#include "nbt/AmmoItem.h"
#include "gun/InventoryAmmoRules.h"
#include "nbt/GunItem.h"
#include "nbt/PackItem.h"
#include "ll/api/memory/Hook.h"
#include "mc/client/gui/controls/renderers/InventoryItemRenderer.h"
#include "mc/client/gui/controls/renderers/HoverTextRenderer.h"
#include "mc/client/gui/components/NinePatchLayer.h"
#include "mc/client/gui/controls/renderers/FlyingItem.h"
#include "mc/client/gui/controls/renderers/FlyingItemRenderer.h"
#include "mc/world/containers/SlotData.h"
#include "mc/client/gui/screens/UIScene.h"
#include "mc/client/gui/screens/controllers/ContainerScreenController.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/item/ItemGroup.h"
#include "mc/deps/minecraft_renderer/resources/OffscreenCaptureDescription.h"
#include "pack/ItemTooltip.h"
#include "mc/client/gui/controls/UIControl.h"
#include "model/GunHudLayout.h"
#include "model/HeatHud.h"
#include "model/ItemIcon.h"
#include "model/KillAmount.h"
#include "model/CursorIconDiagnostics.h"
#include "debug/RenderDebug.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "net/HitFeedbackPacket.h"
#include "net/HudToastPacket.h"
#include "pack/PackItems.h"
#include "config/RuntimeConfig.h"

namespace tacz::client::hud {
namespace {
using Clock=std::chrono::steady_clock;
namespace tip=model::tooltip;
int64_t nowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(); }
auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }
using DrawImage=void (MinecraftUIRenderContext::*)(mce::ClientTexture const&,glm::vec2 const&,glm::vec2 const&,glm::vec2 const&,glm::vec2 const&,bool);
using FlushImages=void (MinecraftUIRenderContext::*)(mce::Color const&,float,HashedString const&);
using Fill=void (MinecraftUIRenderContext::*)(RectangleArea const&,mce::Color const&,float);
using DrawText=void (MinecraftUIRenderContext::*)(Font&,RectangleArea const&,std::string&&,mce::Color const&,float,ui::TextAlignment,TextMeasureData const&,CaretMeasureData const&);
static_assert(std::is_same_v<decltype(&MinecraftUIRenderContext::drawImage),DrawImage>);
static_assert(std::is_same_v<decltype(&MinecraftUIRenderContext::flushImages),FlushImages>);
static_assert(std::is_same_v<decltype(&MinecraftUIRenderContext::fillRectangle),Fill>);
static_assert(std::is_same_v<decltype(static_cast<DrawText>(&MinecraftUIRenderContext::drawText)),DrawText>);
static_assert(std::is_same_v<decltype(&MinecraftUIRenderContext::getLineLength),int (MinecraftUIRenderContext::*)(Font&,std::string const&,float,bool) const>);
using GuiDataGetter=Bedrock::NotNullNonOwnerPtr<GuiData> (IClientInstance::*)();
static_assert(std::is_same_v<decltype(static_cast<GuiDataGetter>(&IClientInstance::getGuiData)),GuiDataGetter>);
static_assert(std::is_same_v<decltype(&IOptionRegistry::getHideHud),bool (IOptionRegistry::*)() const>);
static_assert(std::is_same_v<decltype(&SharedConstants::MajorVersion),int const& (*)()>);
static_assert(std::is_same_v<decltype(&SharedConstants::MinorVersion),int const& (*)()>);
static_assert(std::is_same_v<decltype(&SharedConstants::PatchVersion),int const& (*)()>);
static_assert(std::is_same_v<decltype(static_cast<float (Font::*)() const>(&Font::getScaleFactor)),float (Font::*)() const>);
static_assert(std::is_same_v<decltype(&Font::getWrapHeight),float (Font::*)() const>);
using FontSources=std::pair<Core::PathBuffer<std::string> const&,Core::PathBuffer<std::string> const&> (Font::*)() const;
static_assert(std::is_same_v<decltype(&Font::getFontSources),FontSources>);
constexpr mce::Color White{1.f,1.f,1.f,1.f},Gray{2.f/3,2.f/3,2.f/3,1.f};
struct Texture {
    bool failed=false;
    std::unique_ptr<ResourceLocation> location;
    std::optional<mce::TexturePtr> pointer;
    uint32_t d3dWidth = 0;
    uint32_t d3dHeight = 0;
    uint64_t d3dTexKey = 0;
    std::shared_ptr<std::vector<uint8_t> const> d3dRgba;
};
uint64_t d3dHudTexSerial = 0;
uint64_t d3dGdiTextSerial = 0;
uint64_t d3dGdiUseSeq = 0;
std::shared_ptr<std::vector<uint8_t> const> d3dWhiteRgba;
std::shared_ptr<std::vector<uint8_t> const> d3dFontAtlasRgba;
struct GdiTextTex {
    uint64_t key = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    std::shared_ptr<std::vector<uint8_t> const> rgba;
    uint64_t lastUsed = 0;
};
auto& gdiTextCache = *new std::map<std::pair<std::string, int>, GdiTextTex>; // cacheMutex
struct UnicodeGlyphPage {
    uint64_t                                          texKey  = 0;
    uint32_t                                          width   = 0;
    uint32_t                                          height  = 0;
    uint32_t                                          cellW   = 0;
    uint32_t                                          cellH   = 0;
    std::shared_ptr<std::vector<uint8_t> const>       rgba;
    std::array<model::scope::UnicodeGlyphBounds, 256> bounds{};
    bool                                              ready   = false;
    uint32_t                                          retries = 0;
};
auto& unicodeGlyphPages = *new std::unordered_map<uint32_t, UnicodeGlyphPage>; // UI render thread only
auto& images=*new std::map<std::string,Texture>; // explicit release; no native destructor after engine shutdown
std::mutex cacheMutex,queueMutex,displayCaseHintMutex,toastMutex,killAmountMutex;
struct DisplayCaseHintState {
    bool    active      = false;
    bool    locked      = false;
    int64_t showUntilMs = 0;
};
DisplayCaseHintState displayCaseHint;
struct HudToastState {
    bool        active     = false;
    std::string text;
    int64_t     untilMs    = 0;
    int64_t     durationMs = 2500;
    uint32_t    colorRgb   = 0xFFFFFF;
};
HudToastState hudToast;
uint64_t targetDamageWorld = 0;
int64_t  lastTargetHitMs   = -1;
double   targetDamageTotal = 0.0;
model::killamount::KillAmountState killAmount;
uint64_t killAmountWorld = 0;
std::atomic<bool> killAmountEnable{true};
std::atomic<int64_t> killAmountTimeoutMs{3000};
std::atomic<bool> gunHudEnableAtomic{true};
std::atomic<bool> disableInteractHudTextAtomic{false};
std::atomic<float> hitMarkerStartPosAtomic{4.f};
size_t hudConfigListenerId = 0;
uint64_t world=0,serial=0,boundPackGeneration=0,tooltipPackGeneration=0;
constexpr unsigned TooltipUploadsPerFrame=24,TextureUploadLogLimit=16;
unsigned loggedTextureUploads=0,tooltipUploadsRemaining=0; // cacheMutex
std::optional<std::chrono::nanoseconds> tooltipUploadFrame;
uintptr_t clientOwner=0;
std::optional<model::RenderResourceKey> resourceKey;
bool loggedGuiIcon=false; // cacheMutex, reset with the texture scope
struct TooltipBackground {
    std::string resourcePath="textures/ui/purpleBorder";
    ResourceFileSystem fs=ResourceFileSystem::UserPackage;
    tip::SliceStyle slice=tip::DefaultSliceStyle;
    bool fromNativeLayer=false;
};
struct CachedTooltipBackground {
    model::RenderResourceKey key;
    TooltipBackground background;
};
std::optional<CachedTooltipBackground> tooltipBackground; // cacheMutex
std::weak_ptr<mce::TextureGroup> textureOwner;
std::string crosshair="dot_1",ammoGun;
int64_t countAt=-1;
int reserve=0;
float heatScale=.25f;
uint64_t loggedHudRevision=~uint64_t(0);
std::atomic<bool> warned{false};
std::atomic<bool> enabled{false};
model::hud::HitMarker marker;
struct Hit { uint64_t world; int64_t at; pack::ResourceId gun; bool head,kill; };
std::vector<Hit> pending;
ll::event::ListenerPtr listener;
std::mutex tooltipDiagMutex;
std::atomic<int64_t> tooltipDiagUntil{0};
int64_t tooltipDiagStart=0,tooltipDiagLast=0;
uint64_t tooltipBuildCalls=0,tooltipRenderCalls=0,tooltipFontCalls=0;
std::atomic<uint64_t> tooltipUpdateCalls{0},tooltipSlotUpdateCalls{0};
std::atomic<bool> tooltipUpdateHook{false};
int tooltipUpdateHookCode=-1;
uint64_t tooltipUpdateStart=0,tooltipSlotUpdateStart=0; // tooltipDiagMutex
unsigned tooltipDiagLines=0;
std::set<std::string> tooltipDiagEdges;
enum class TooltipStyleKind { Gun, Ammo, NativeAttachment, Other, Inventory, Refit, Count };
constexpr unsigned TooltipStyleMaxLines=12;
constexpr size_t TooltipStyleMaxTextBytes=4096;
constexpr std::array TooltipStyleNames{"native-gun","native-ammo","native-attachment","native-other","inventory-self","refit-self"};
std::array<unsigned,static_cast<size_t>(TooltipStyleKind::Count)> tooltipStyleSamples{};
std::atomic<unsigned> tooltipStyleRemaining{0};
std::map<std::string,pack::ItemKind,std::less<>> tooltipStyleItems; // tooltipDiagMutex
uint64_t tooltipStyleWorld=0,tooltipStyleWindow=0; // tooltipDiagMutex

bool tooltipStyleActive() {
    return tooltipStyleRemaining.load(std::memory_order_relaxed) && nowMs()<tooltipDiagUntil.load(std::memory_order_relaxed);
}

void tooltipTrace(char const* phase,std::string const& id,bool shift,uintptr_t owner=0) {
    if (!tooltipDiagUntil.load(std::memory_order_relaxed)) return;
    std::lock_guard lock(tooltipDiagMutex);
    auto until=tooltipDiagUntil.load(); if (!until) return;
    auto now=nowMs();
    if (std::string_view(phase)=="generate") ++tooltipBuildCalls;
    if (std::string_view(phase)=="render") ++tooltipRenderCalls;
    if (std::string_view(phase)=="font") ++tooltipFontCalls;
    auto key=std::string(phase)+":"+id+":"+std::to_string(shift)+":"+std::to_string(owner);
    bool expired=now>=until;
    // One summary per second plus a bounded set of edges, never per-frame logs.
    bool edge=std::string_view(phase)!="font" && tooltipDiagLines<16 && tooltipDiagEdges.insert(key).second;
    if (expired || now-tooltipDiagLast>=1000 || (edge && tooltipDiagLines<16)) {
        if (tooltipDiagLines<60-TooltipStyleMaxLines || expired) { // reserve armed/END and style samples within 64 lines
            logger().info("[tooltip-diag] elapsedMs={} phase={} id/control={} owner={} shift={} queueShift={} asyncShift={} generate={} render={} font={} update={} slotUpdate={} updateHook={} thread={}{}",
                now-tooltipDiagStart,phase,id,owner,shift,
                ((GetKeyState(VK_LSHIFT)|GetKeyState(VK_RSHIFT))&0x8000)!=0,
                ((GetAsyncKeyState(VK_LSHIFT)|GetAsyncKeyState(VK_RSHIFT))&0x8000)!=0,
                tooltipBuildCalls,tooltipRenderCalls,tooltipFontCalls,
                tooltipUpdateCalls.load(std::memory_order_relaxed)-tooltipUpdateStart,
                tooltipSlotUpdateCalls.load(std::memory_order_relaxed)-tooltipSlotUpdateStart,tooltipUpdateHook.load(),
                GetCurrentThreadId(),expired ? " END" : "");
            ++tooltipDiagLines;
        }
        tooltipDiagLast=now;
    }
    if (expired) {
        logger().info("[tooltip] hooks update={} calls={} windowCalls={} slotUpdateCalls={} code={} phase=end",
            tooltipUpdateHook.load(),tooltipUpdateCalls.load(),tooltipUpdateCalls.load()-tooltipUpdateStart,
            tooltipSlotUpdateCalls.load()-tooltipSlotUpdateStart,tooltipUpdateHookCode);
        tooltipDiagUntil=0;
        tooltipStyleRemaining=0;
        tooltipStyleItems.clear();
    }
}
std::atomic<bool> nativeAttachmentTooltip{false};
std::set<std::string> iconScreens;
std::set<std::string> iconDiagnostics;
model::CursorIconDiagnostics cursorDiagnostics; // cacheMutex protects diagnostic quotas
// No controller/ItemStack/native ownership retained. The renderer address is
// only a lookup key; every update replaces it, render validates owner + world.
struct SlotWorkbenchBinding {
    uint64_t         generation = 0;
    uintptr_t        owner      = 0;
    int              renderId   = 0;
    int              aux        = 0;
    pack::ResourceId blockId;

    bool matches(uint64_t current, uintptr_t requestedOwner, int id, int auxiliary) const {
        return current && current == generation && (!requestedOwner || requestedOwner == owner)
            && id == renderId && auxiliary == aux;
    }
};
struct SlotCustomBlockBinding {
    uint64_t  generation      = 0;
    uintptr_t owner           = 0;
    int       renderId        = 0;
    int       aux             = 0;
    uint64_t  nbtRevisionHash = 0;
    ItemStack stack;

    bool matches(uint64_t current, uintptr_t requestedOwner, int id, int auxiliary) const {
        return current && current == generation && (!requestedOwner || requestedOwner == owner)
            && id == renderId && auxiliary == aux && !stack.isNull();
    }
};
std::map<InventoryItemRenderer const*,pack::SlotIconBinding> slotIdentities;
std::map<InventoryItemRenderer const*,SlotWorkbenchBinding> slotWorkbenchIds;
std::map<InventoryItemRenderer const*,SlotCustomBlockBinding> slotCustomBlockStacks;
std::map<std::string,uint64_t> iconDrawCounts;
std::unordered_map<std::string,std::vector<std::string>> tooltipIcons;
struct CachedAttachmentTooltip {
    pack::ResourceId id;
    pack::AttachmentTooltipVariants variants;
    pack::AttachmentRichTooltip attachment;
    uint64_t lastUsed;
};
struct CachedRichTooltip {
    pack::RichTooltip rich;
    uint64_t lastUsed = 0;
};
constexpr size_t AttachmentTooltipKeyLimit=4096;
constexpr size_t RichTooltipCacheLimit=1024;
std::map<std::string,std::shared_ptr<CachedAttachmentTooltip>> attachmentTooltips;
std::map<pack::ResourceId,std::shared_ptr<CachedAttachmentTooltip>> attachmentTooltipsById;
std::map<std::string,CachedRichTooltip> richTooltips;
std::map<pack::ResourceId,std::vector<pack::SupportedGunIcon>> supportedGunIconsCache;
uint64_t attachmentTooltipUse=0; // cacheMutex
uint64_t richTooltipUse=0;       // cacheMutex
uint64_t tooltipWorld=0;
bool tooltipShowTaczId=false;
int richTooltipMissLogs=0;
bool currentShowTaczId() {
    return config::clientConfig().enableTaczIdInTooltip && hitboxdebug::lamiumItemDetailsEnabled();
}
void clearTooltipCaches() { // cacheMutex held by caller
    tooltipIcons.clear();
    attachmentTooltips.clear();
    attachmentTooltipsById.clear();
    richTooltips.clear();
    supportedGunIconsCache.clear();
    richTooltipMissLogs=0;
}
std::shared_ptr<CachedAttachmentTooltip> storeAttachmentTooltipLocked(uint64_t generation,uint64_t packGeneration,bool showId,
    std::optional<pack::ResourceId> const& id,pack::AttachmentTooltipVariants variants,pack::AttachmentRichTooltip attachment) {
    if (tooltipWorld!=generation || tooltipPackGeneration!=packGeneration || tooltipShowTaczId!=showId) clearTooltipCaches();
    tooltipWorld=generation; tooltipPackGeneration=packGeneration; tooltipShowTaczId=showId;
    auto entry=std::make_shared<CachedAttachmentTooltip>(CachedAttachmentTooltip{
        id.value_or(pack::ResourceId{}),std::move(variants),std::move(attachment),++attachmentTooltipUse});
    attachmentTooltips.insert_or_assign(entry->variants.collapsed,entry);
    attachmentTooltips.insert_or_assign(entry->variants.expanded,entry);
    if (id && !id->ns.empty() && !id->path.empty()) attachmentTooltipsById.insert_or_assign(*id,entry);
    // A cached native tooltip can survive generation for other slots. Evict
    // the oldest pair together so a recent hover keeps both Shift lookup keys.
    while (attachmentTooltips.size()>AttachmentTooltipKeyLimit) {
        auto oldest=std::min_element(attachmentTooltips.begin(),attachmentTooltips.end(),[](auto const& a,auto const& b) {
            return a.second->lastUsed<b.second->lastUsed;
        })->second;
        std::erase_if(attachmentTooltips,[&](auto const& item) { return item.second==oldest; });
        std::erase_if(attachmentTooltipsById,[&](auto const& item) { return item.second==oldest; });
    }
    return entry;
}
thread_local bool tooltipRendering=false;
struct TooltipImage { float x,y; std::string path; };
thread_local std::vector<TooltipImage> tooltipImages;

struct TooltipStyleTicket {
    uint64_t window,world;
    TooltipStyleKind kind;
    bool shift;
};

unsigned tooltipStyleBit(TooltipStyleTicket const& ticket) {
    return ticket.kind>=TooltipStyleKind::Inventory && ticket.shift ? 2 : 1;
}

std::optional<TooltipStyleTicket> tooltipStyleTicket(TooltipStyleKind kind,bool shift,std::string_view text={}) {
    if (!tooltipStyleActive()) return std::nullopt;
    auto const generation=shooter::worldToken();
    std::lock_guard lock(tooltipDiagMutex);
    if (!generation || !tooltipStyleActive()) return std::nullopt;
    if (kind==TooltipStyleKind::Other && tooltipStyleWorld==generation && text.size()<=TooltipStyleMaxTextBytes) {
        auto it=tooltipStyleItems.find(text);
        if (it!=tooltipStyleItems.end()) {
            switch (it->second) {
            case pack::ItemKind::Gun: kind=TooltipStyleKind::Gun; break;
            case pack::ItemKind::Ammo: kind=TooltipStyleKind::Ammo; break;
            case pack::ItemKind::Attachment: kind=TooltipStyleKind::NativeAttachment; break;
            }
        }
    }
    TooltipStyleTicket const ticket{tooltipStyleWindow,generation,kind,shift};
    if (tooltipStyleSamples[static_cast<size_t>(kind)] & tooltipStyleBit(ticket)) return std::nullopt;
    return ticket;
}

void logTooltipStyle(TooltipStyleTicket const& ticket,std::string geometry,std::string details={}) {
    std::lock_guard lock(tooltipDiagMutex);
    if (ticket.window!=tooltipStyleWindow || ticket.world!=shooter::worldToken() || !tooltipStyleActive()) return;
    auto& samples=tooltipStyleSamples[static_cast<size_t>(ticket.kind)];
    auto const bit=tooltipStyleBit(ticket);
    if (samples & bit) return;
    samples|=bit;
    tooltipStyleRemaining.fetch_sub(details.empty() ? 1 : 2,std::memory_order_relaxed);
    auto const source=TooltipStyleNames[static_cast<size_t>(ticket.kind)];
    logger().info("[tooltip-style] world={} source={} shift={} {}",ticket.world,source,ticket.shift,geometry);
    if (!details.empty()) logger().info("[tooltip-style] world={} source={} shift={} {}",ticket.world,source,ticket.shift,details);
}

struct TooltipStyleFontDraw {
    size_t bytes;
    std::array<unsigned char,16> prefix;
    float x,y;
    mce::Color color,reset,dark;
    bool shadow,darken;
    float padding,wrapHeight,fontScale;
    std::optional<int> widthAtOne;
};

struct TooltipStyleFontSample {
    std::array<TooltipStyleFontDraw,2> draws{};
    size_t count=0;
};

thread_local TooltipStyleFontSample* tooltipStyleFontSample=nullptr;
struct TooltipStyleFontScope {
    TooltipStyleFontSample* previous;
    explicit TooltipStyleFontScope(TooltipStyleFontSample* sample) : previous(tooltipStyleFontSample) { tooltipStyleFontSample=sample; }
    ~TooltipStyleFontScope() { tooltipStyleFontSample=previous; }
};

std::string tooltipStyleColor(mce::Color color) { return fmt::format("({},{},{},{})",color.r,color.g,color.b,color.a); }

std::string tooltipStyleFontDetails(TooltipStyleFontSample const& font) {
    fmt::memory_buffer result;
    fmt::format_to(std::back_inserter(result),"fontDrawsCaptured={}",font.count);
    for (size_t i=0;i<font.count;++i) {
        auto const& line=font.draws[i];
        fmt::format_to(std::back_inserter(result)," draw{}={{bytes={} prefixHex=",i,line.bytes);
        for (size_t j=0;j<std::min(line.bytes,line.prefix.size());++j)
            fmt::format_to(std::back_inserter(result),"{:02x}",line.prefix[j]);
        fmt::format_to(std::back_inserter(result)," xy=({},{}) rgba={} reset={} dark={} shadow={} darken={} padding={} wrapHeight={} fontScale={} widthAtOne={}}}",
            line.x,line.y,tooltipStyleColor(line.color),tooltipStyleColor(line.reset),tooltipStyleColor(line.dark),line.shadow,line.darken,
            line.padding,line.wrapHeight,line.fontScale,line.widthAtOne ? std::to_string(*line.widthAtOne) : "unavailable");
    }
    return fmt::to_string(result);
}

size_t tooltipStyleLineCount(std::string_view text) {
    return text.empty() ? 0 : 1+static_cast<size_t>(std::count(text.begin(),text.end(),'\n'));
}

std::string tooltipStyleLayer(NinePatchLayer const* layer) {
    if (!layer) return "layer=absent";
    auto const& desc=layer->desc.get();
    auto const& texture=layer->texture.get();
    auto const& location=texture.mResourceLocationPtr;
    auto const& data=texture.mClientTexture;
    auto const* image=data ? &data->mTextureDescription.get() : nullptr;
    std::string_view path;
    if (location) path=static_cast<std::string const&>(location->mPath.get());
    fmt::memory_buffer result;
    fmt::format_to(std::back_inserter(result),"layer=present layerWH=({},{}) excluded={} resource={:?} fs={} textureData={} textureWH=({},{}) imageWH=({},{}) bordersWENS=({},{},{},{}) u=({},{},{},{}) v=({},{},{},{})",
        layer->w,layer->h,layer->excluded,path.substr(0,256),location ? static_cast<int>(location->mFileSystem) : -1,
        static_cast<bool>(data),image ? image->mWidth : 0,image ? image->mHeight : 0,
        desc.imgW,desc.imgH,desc.w,desc.e,desc.n,desc.s,desc.u0,desc.u1,desc.u2,desc.u3,desc.v0,desc.v1,desc.v2,desc.v3);
    if (std::isfinite(layer->w) && std::isfinite(layer->h) && layer->w>0 && layer->h>0) {
        for (size_t i=0;i<std::size(layer->quads);++i) {
            auto const& quad=layer->quads[i].get();
            fmt::format_to(std::back_inserter(result)," q{}=({},{},{},{}|{},{},{},{})",i,
                quad.x0,quad.y0,quad.x1,quad.y1,quad.u0,quad.v0,quad.u1,quad.v1);
        }
    }
    return fmt::to_string(result);
}

void logNativeTooltipStyle(TooltipStyleTicket const& ticket,HoverTextRenderer const& renderer,UIControl const& owner,
    IClientInstance& client,int pass,TooltipStyleFontSample const& font) {
    auto const& content=renderer.mContent.get();
    auto const& formatted=renderer.mFormattedContent.get();
    if (content.empty() || !(owner.mAlpha>0)) return;
    auto const box=renderer.mBoxDimensions.get();
    if (!font.count && !(std::isfinite(box.x) && std::isfinite(box.y) && box.x>0 && box.y>0)) return;
    auto const cursor=renderer.mCursorPosition.get(),offset=renderer.mOffset.get();
    auto const gui=client.getGuiData();
    auto const viewport=gui->mScreenSizeData->clientUIScreenSize.get();
    logTooltipStyle(ticket,fmt::format("control={:?} pass={} alpha={} viewport=({},{}) guiScale={} maxWidth={} cursor=({},{}) rendererOffset=({},{}) rendererBox=({},{}) contentBytes={} contentLines={} formattedBytes={} formattedLines={} {}",
        std::string_view(owner.mName.get()).substr(0,128),pass,owner.mAlpha,viewport.x,viewport.y,gui->mGuiScale,
        renderer.mMaxWidth,cursor.x,cursor.y,offset.x,offset.y,box.x,box.y,content.size(),tooltipStyleLineCount(content),
        formatted.size(),tooltipStyleLineCount(formatted),tooltipStyleLayer(renderer.mLayer.get())),tooltipStyleFontDetails(font));
}

void logSelfDrawnTooltipStyle(TooltipStyleTicket const& ticket,IClientInstance& client,std::string_view id,glm::vec2 cursor,
    glm::vec2 viewport,tip::BoxLayout const& box,float wrapHeight,float alpha,size_t lines,
    std::string_view styleSource,std::string_view resource) {
    auto const gui=client.getGuiData();
    logTooltipStyle(ticket,fmt::format("id={:?} viewport=({},{}) guiScale={} cursor=({},{}) boxXYWH=({},{},{},{}) boxOffset=({},{}) textXYWH=({},{},{},{}) lines={} inset={} wrapHeight={} lineAdvance={} scale={} alpha={} flippedLeft={} styleSource={} resource={:?}",
        id.substr(0,128),viewport.x,viewport.y,gui->mGuiScale,cursor.x,cursor.y,box.boxX,box.boxY,box.boxW,box.boxH,
        box.boxX-cursor.x,box.boxY-cursor.y,box.textX,box.textY,box.textW,box.textH,lines,tip::PadLeft*box.scale,
        wrapHeight,box.lineStep,box.scale,alpha,box.flippedLeft,styleSource,resource.substr(0,256)));
}

class HitHandler final : public ll::network::PacketHandlerBase<HitHandler,net::HitFeedbackPacket> {
public:
    void handlePacket(NetworkIdentifier const&,NetEventCallback&,ll::network::PacketSide,net::HitFeedbackPacket const& packet) const {
        auto generation=shooter::worldToken(); if (!enabled || !generation) return;
        auto gun=pack::ResourceId::parse(packet.gunId); if (!gun) return;
        auto const now = nowMs();
        {
            std::lock_guard lock(queueMutex);
            if (generation!=shooter::worldToken() || pending.size()>=128) return;
            pending.push_back({generation,now,*gun,packet.headshot,packet.kill});
        }
        if (packet.kill && killAmountEnable.load(std::memory_order_relaxed)) {
            std::lock_guard kLock(killAmountMutex);
            if (generation == shooter::worldToken()) {
                if (killAmountWorld != generation) {
                    killAmount.reset();
                    killAmountWorld = generation;
                }
                killAmount.markKill(now, killAmountTimeoutMs.load(std::memory_order_relaxed));
            }
        }
        auto displayId = pack::ResourceId::parse(packet.displayId);
        ll::thread::ClientThreadExecutor::getDefault().execute([generation,gun=*gun,displayId,head=packet.headshot,kill=packet.kill] {
            if (enabled && generation==shooter::worldToken()) {
                sound::playGunSound(gun,displayId,head ? "head_hit" : "flesh_hit",1,1);
                if (kill) sound::playGunSound(gun,displayId,"kill",1,1);
            }
        });
    }
};

class ToastHandler final : public ll::network::PacketHandlerBase<ToastHandler, net::HudToastPacket> {
public:
    void handlePacket(
        NetworkIdentifier const&,
        NetEventCallback&,
        ll::network::PacketSide side,
        net::HudToastPacket const& packet
    ) const {
        if (side != ll::network::PacketSide::Client) return;
        auto generation = shooter::worldToken();
        if (!enabled || !generation) return;
        ll::thread::ClientThreadExecutor::getDefault().execute(
            [generation,
             key        = packet.key,
             args       = packet.args,
             ammoIdArg  = packet.ammoIdArg,
             durationMs = packet.durationMs,
             colorRgb   = packet.colorRgb] {
                if (enabled && generation == shooter::worldToken()) {
                    showLocalizedToast(key, args, ammoIdArg, durationMs, colorRgb);
                }
            }
        );
    }
};

void releaseTextures() {
    auto owner=textureOwner.lock();
    for (auto& [id,image]:images) {
        image.pointer.reset();
        if (owner && image.location) owner->unloadTexture(*image.location,false);
    }
    images.clear(); textureOwner.reset(); resourceKey.reset(); iconScreens.clear(); iconDiagnostics.clear();
    gdiTextCache.clear();
    unicodeGlyphPages.clear();
    d3dWhiteRgba.reset();
    d3dFontAtlasRgba.reset();
    d3dGdiUseSeq = 0;
    loggedGuiIcon=false;
}

std::shared_ptr<std::vector<uint8_t> const> const& ensureHudD3DWhite() {
    if (!d3dWhiteRgba) {
        d3dWhiteRgba = std::make_shared<std::vector<uint8_t> const>(std::vector<uint8_t>{255, 255, 255, 255});
    }
    return d3dWhiteRgba;
}

std::shared_ptr<std::vector<uint8_t> const> const& ensureHudD3DFontAtlas() {
    if (!d3dFontAtlasRgba) {
        d3dFontAtlasRgba = std::make_shared<std::vector<uint8_t> const>(model::textshow::buildFontAtlasRgba());
    }
    return d3dFontAtlasRgba;
}

std::string stripMcColorCodes(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (i + 2 < s.size()
            && static_cast<unsigned char>(s[i]) == 0xC2u
            && static_cast<unsigned char>(s[i + 1]) == 0xA7u) {
            i += 2;
            continue;
        }
        out.push_back(s[i]);
    }
    return out;
}

bool isPrintableAsciiOnly(std::string_view s) {
    for (unsigned char c : s) {
        if (c < 0x20u || c > 0x7Eu) return false;
    }
    return true;
}

GdiTextTex const* getOrRasterizeGdiText(std::string const& text, int pxH) {
    if (text.empty() || pxH <= 0) return nullptr;
    auto const key = std::make_pair(text, pxH);
    if (auto it = gdiTextCache.find(key); it != gdiTextCache.end()) {
        it->second.lastUsed = ++d3dGdiUseSeq;
        return it->second.rgba ? &it->second : nullptr;
    }

    int const wLen = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (wLen <= 0) return nullptr;
    std::wstring wide(static_cast<size_t>(wLen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), wLen);

    HDC hdc = CreateCompatibleDC(nullptr);
    if (!hdc) return nullptr;
    HFONT font = CreateFontW(
        -pxH, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"
    );
    if (!font) {
        DeleteDC(hdc);
        return nullptr;
    }
    HGDIOBJ prevFont = SelectObject(hdc, font);
    SIZE    sz{0, 0};
    GetTextExtentPoint32W(hdc, wide.c_str(), wLen, &sz);
    int const w = std::clamp(static_cast<int>(sz.cx) + 4, 1, 2048);
    int const h = std::clamp(static_cast<int>(sz.cy) + 2, 1, 256);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = w;
    bmi.bmiHeader.biHeight      = -h;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void*   dibBits = nullptr;
    HBITMAP dib     = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
    std::vector<uint8_t> rgba;
    if (dib && dibBits) {
        HGDIOBJ prevBmp = SelectObject(hdc, dib);
        std::memset(dibBits, 0, static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        ExtTextOutW(hdc, 1, 1, 0, nullptr, wide.c_str(), static_cast<UINT>(wLen), nullptr);
        GdiFlush();
        auto const* px = static_cast<uint8_t const*>(dibBits);
        size_t const n = static_cast<size_t>(w) * static_cast<size_t>(h);
        rgba.resize(n * 4u);
        for (size_t i = 0; i < n; ++i) {
            uint8_t const lum = std::max({px[i * 4u + 0], px[i * 4u + 1], px[i * 4u + 2]});
            rgba[i * 4u + 0]  = 255;
            rgba[i * 4u + 1]  = 255;
            rgba[i * 4u + 2]  = 255;
            rgba[i * 4u + 3]  = lum;
        }
        SelectObject(hdc, prevBmp);
    }
    if (dib) DeleteObject(dib);
    SelectObject(hdc, prevFont);
    DeleteObject(font);
    DeleteDC(hdc);
    if (rgba.empty()) return nullptr;

    if (gdiTextCache.size() >= 16) {
        auto oldest = gdiTextCache.begin();
        for (auto it = gdiTextCache.begin(); it != gdiTextCache.end(); ++it) {
            if (it->second.lastUsed < oldest->second.lastUsed) oldest = it;
        }
        gdiTextCache.erase(oldest);
    }
    GdiTextTex entry;
    entry.key      = 0x485544FE00000000ULL | (++d3dGdiTextSerial);
    entry.width    = static_cast<uint32_t>(w);
    entry.height   = static_cast<uint32_t>(h);
    entry.rgba     = std::make_shared<std::vector<uint8_t> const>(std::move(rgba));
    entry.lastUsed = ++d3dGdiUseSeq;
    auto [insIt, _] = gdiTextCache.emplace(key, std::move(entry));
    return &insIt->second;
}

UnicodeGlyphPage const* getOrLoadUnicodeGlyphPage(
    Font&                     drawFont,
    MinecraftUIRenderContext& context,
    uint32_t                  page
) {
    uint32_t const p     = page & 0xFFu;
    auto&          entry = unicodeGlyphPages[p];
    if (entry.ready && entry.rgba) return &entry;
    if (entry.retries >= 120u) return nullptr;

    auto const  sources  = drawFont.getFontSources();
    std::string prefix   = model::scope::resolveUnicodeFontPrefix(static_cast<std::string const&>(sources.second));
    std::string pagePath = fmt::format("{}{:02X}", prefix, p);

    cg::ImageBuffer* img = nullptr;
    auto tryLoad = [&](mce::TextureGroup* tg) {
        if (!tg || img) return;
        ResourceLocation loc(Core::PathView(pagePath), ResourceFileSystem::UserPackage);
        img = tg->getCachedImageOrLoadAsync(loc);
        if (!img) {
            ResourceLocation locDefault{Core::PathView{pagePath}};
            img = tg->getCachedImageOrLoadAsync(locDefault);
        }
    };
    tryLoad(drawFont.mTextureGroup.get());
    if (!img) {
        tryLoad(context.mTextureGroup.get());
    }

    if (!img) {
        ++entry.retries;
        return nullptr;
    }
    auto const&    desc = img->mImageDescription.get();
    auto const&    blob = img->mStorage.get();
    uint32_t const w    = desc.mWidth;
    uint32_t const h    = desc.mHeight;
    if (w < 16u || h < 16u || (w % 16u) != 0u || (h % 16u) != 0u || blob.empty()) {
        ++entry.retries;
        return nullptr;
    }

    size_t const         pxCount = static_cast<size_t>(w) * static_cast<size_t>(h);
    std::vector<uint8_t> rgba(pxCount * 4u);
    auto const*          src = reinterpret_cast<uint8_t const*>(blob.data());
    if (blob.size() >= pxCount * 4u) {
        std::memcpy(rgba.data(), src, pxCount * 4u);
        bool const isBgra = desc.mTextureFormat == mce::TextureFormat::B8g8r8a8Unorm
                         || desc.mTextureFormat == mce::TextureFormat::B8g8r8a8UnormSrgb;
        if (isBgra) {
            for (size_t i = 0; i < pxCount; ++i) {
                std::swap(rgba[i * 4u + 0], rgba[i * 4u + 2]);
            }
        }
    } else if (blob.size() >= pxCount * 2u) {
        for (size_t i = 0; i < pxCount; ++i) {
            uint8_t const lum = src[i * 2u + 0];
            uint8_t const alp = src[i * 2u + 1];
            rgba[i * 4u + 0]  = lum;
            rgba[i * 4u + 1]  = lum;
            rgba[i * 4u + 2]  = lum;
            rgba[i * 4u + 3]  = alp;
        }
    } else if (blob.size() >= pxCount) {
        for (size_t i = 0; i < pxCount; ++i) {
            rgba[i * 4u + 0] = 255;
            rgba[i * 4u + 1] = 255;
            rgba[i * 4u + 2] = 255;
            rgba[i * 4u + 3] = src[i];
        }
    } else {
        ++entry.retries;
        return nullptr;
    }

    for (uint32_t c = 0; c < 256u; ++c) {
        entry.bounds[c] = model::scope::scanUnicodeGlyphBounds(rgba.data(), w, h, c);
    }
    entry.texKey = 0x485544FC00000000ULL | static_cast<uint64_t>(p);
    entry.width  = w;
    entry.height = h;
    entry.cellW  = w / 16u;
    entry.cellH  = h / 16u;
    entry.rgba   = std::make_shared<std::vector<uint8_t> const>(std::move(rgba));
    entry.ready  = true;
    return &entry;
}
Texture* texture(mce::TextureGroup& group,std::string const& path,unsigned* uploadBudget=nullptr) {
    if (auto it=images.find(path);it!=images.end()) return it->second.failed ? nullptr : &it->second;
    if (uploadBudget) {
        if (!*uploadBudget) return nullptr;
        --*uploadBudget;
    }
    auto& result=images.try_emplace(path).first->second;
    result.failed=true;
    auto bytes=TaczMod::getInstance().gunPacks().readFile(path,pack::ResourceLookup::Direct);
    if (!bytes) { logger().warn("[hud] missing image {}; skipped",path); return nullptr; }
    if (bytes->size()>static_cast<size_t>(std::numeric_limits<int>::max())) return nullptr;
    int w=0,h=0,n=0;
    auto pixels=stbi_load_from_memory(reinterpret_cast<stbi_uc const*>(bytes->data()),static_cast<int>(bytes->size()),&w,&h,&n,4);
    if (!pixels) { logger().warn("[hud] invalid PNG {}; skipped",path); return nullptr; }
    std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> owned(pixels,stbi_image_free);
    if (w<1 || h<1 || w>8192 || h>8192) return nullptr;
    if (path.starts_with("assets/tacz/textures/crosshair/") || path.starts_with("assets/tacz/textures/hud/")) {
        size_t const byteCount = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
        result.d3dWidth        = static_cast<uint32_t>(w);
        result.d3dHeight       = static_cast<uint32_t>(h);
        result.d3dTexKey       = 0x4855440000000000ULL | (++d3dHudTexSerial);
        result.d3dRgba         = std::make_shared<std::vector<uint8_t> const>(pixels, pixels + byteCount);
    }
    mce::Image image(static_cast<uint32>(w),static_cast<uint32>(h),mce::ImageFormat::RGBA8Unorm,mce::ImageUsage::SRGB);
    image.mAlphaUsage=mce::AlphaUsage::Transparent;
    image.setRawImage(mce::Blob(pixels,size_t(w)*h*4));
    auto name="tacz/ui/"+std::to_string(world)+"/"+std::to_string(++serial);
    result.location=std::make_unique<ResourceLocation>(Core::PathView(name),ResourceFileSystem::Raw);
    auto& uploaded=group.uploadTexture(*result.location,cg::ImageBuffer(std::move(image)));
    result.pointer.emplace(uploaded,*result.location,cg::TextureSetLayerType::Color);
    auto const* uploadedData=result.pointer->mClientTexture.get();
    if (!uploadedData || !uploadedData->mClientTexture.get() || uploadedData->mIsMissingTexture==IsMissingTexture::Yes) {
        result.pointer.reset();
        logger().warn("[hud] uploaded texture missing {}; skipped",path);
        return nullptr;
    }
    result.failed=false;
    if (loggedTextureUploads<TextureUploadLogLimit) {
        ++loggedTextureUploads;
        logger().info("[ui-texture] uploaded path={} size={}x{} world={}",path,w,h,world);
    }
    return &result;
}
Texture* texture(MinecraftUIRenderContext& context,std::string const& path,unsigned* uploadBudget=nullptr) {
    return texture(*context.mTextureGroup,path,uploadBudget);
}
mce::TexturePtr const* iconTexture(mce::TextureGroup& group,std::string const& path) {
    auto const* icon=texture(group,path);
    auto const* data=icon && icon->pointer ? icon->pointer->mClientTexture.get() : nullptr;
    return data && data->mClientTexture.get() && data->mIsMissingTexture!=IsMissingTexture::Yes ? &*icon->pointer : nullptr;
}
bool image(MinecraftUIRenderContext& context,std::string const& path,glm::vec2 pos,glm::vec2 size,
    mce::Color color=White,float alpha=1,glm::vec2 uv={0,0},glm::vec2 span={1,1}) {
    auto const* icon=iconTexture(*context.mTextureGroup,path); if (!icon) return false;
    auto const* data=icon->mClientTexture.get();
    context.drawImage(*data->mClientTexture,pos,size,uv,span,false);
    context.flushImages(color,alpha,HashedString{"ui_textured_and_glcolor"});
    return true;
}
void text(MinecraftUIRenderContext& context,Font& font,std::string value,glm::vec2 pos,float scale,mce::Color color,bool shadow=false) {
    TextMeasureData const measure{scale,0,shadow,false,false,ui::TextAlignment::Left};
    CaretMeasureData const caret{-1,false};
    context.drawText(font,RectangleArea{pos.x,pos.x+180,pos.y,pos.y+16*scale},std::move(value),color,1,ui::TextAlignment::Left,measure,caret);
}
void textManualShadow(MinecraftUIRenderContext& context,Font& font,std::string value,glm::vec2 pos,float scale,mce::Color color,bool isUnicode) {
    if (value.empty() || color.a<=0.f) return;
    float const shadowOff=(isUnicode ? 0.5f : 1.0f)*scale;
    float const rectW=std::max(180.f,static_cast<float>(context.getLineLength(font,value,scale,false))+8.f);
    TextMeasureData const measure{scale,0,false,false,false,ui::TextAlignment::Left};
    CaretMeasureData const caret{-1,false};
    mce::Color const shadowColor{color.r*0.25f,color.g*0.25f,color.b*0.25f,color.a};
    context.drawText(font,RectangleArea{pos.x+shadowOff,pos.x+shadowOff+rectW,pos.y+shadowOff,pos.y+shadowOff+16.f*scale},
        std::string(value),shadowColor,color.a,ui::TextAlignment::Left,measure,caret);
    context.drawText(font,RectangleArea{pos.x,pos.x+rectW,pos.y,pos.y+16.f*scale},
        std::move(value),color,color.a,ui::TextAlignment::Left,measure,caret);
}
std::shared_ptr<Font> bitmapFont(FontRepository const& repo) {
    auto const& originals=repo.mOriginalMinecraftFonts.get();
    if (auto it=originals.find(repo.mDefaultFontId);it!=originals.end() && it->second) return it->second;
    // A handle retains its original/default font even when getFont() resolves a
    // modern UI font override. Do not alter repository-wide font preferences.
    return repo.mFontHandle->mDefaultFont;
}
std::shared_ptr<Font> unicodeFont(FontRepository const& repo) {
    auto const& originals=repo.mOriginalMinecraftFonts.get();
    if (auto it=originals.find(repo.mUnicodeFontId);it!=originals.end() && it->second) return it->second;
    if (repo.mUnicodeFontHandle->mDefaultFont) return repo.mUnicodeFontHandle->mDefaultFont;
    if (auto it=originals.find(repo.mDefaultFontId);it!=originals.end() && it->second) return it->second;
    return repo.mFontHandle->mDefaultFont;
}
mce::Color rgb(uint32_t value) {
    return {float((value>>16)&255)/255.f,float((value>>8)&255)/255.f,float(value&255)/255.f,1.f};
}
void applyHudConfig(model::config::ClientConfig const& cfg) {
    {
        std::lock_guard lock(cacheMutex);
        crosshair = model::hud::crosshairType(cfg.crosshairType);
    }
    killAmountEnable.store(cfg.killAmountEnable, std::memory_order_relaxed);
    killAmountTimeoutMs.store(
        model::killamount::durationMsFromSeconds(model::killamount::clampDurationSeconds(cfg.killAmountDurationSecond)),
        std::memory_order_relaxed);
    gunHudEnableAtomic.store(cfg.gunHudEnable, std::memory_order_relaxed);
    disableInteractHudTextAtomic.store(cfg.disableInteractHudText, std::memory_order_relaxed);
    hitMarkerStartPosAtomic.store(static_cast<float>(cfg.hitMarketStartPosition), std::memory_order_relaxed);
}
void configure() {
    applyHudConfig(config::clientConfig());
}
bool isZhLocale(std::string_view locale) {
    return locale.size() >= 2
        && (locale[0] == 'z' || locale[0] == 'Z')
        && (locale[1] == 'h' || locale[1] == 'H');
}
std::string formatKeyCodeName(int keyCode, bool isZh) {
    switch (keyCode) {
    case -99: return isZh ? "左键" : "Left Click";
    case -98: return isZh ? "右键" : "Right Click";
    case -97: return isZh ? "中键" : "Middle Click";
    case Keyboard::Lshift:
    case VK_LSHIFT: return isZh ? "左Shift" : "Left Shift";
    case VK_RSHIFT: return isZh ? "右Shift" : "Right Shift";
    case Keyboard::Control:
    case VK_LCONTROL: return isZh ? "左Ctrl" : "Left Ctrl";
    case VK_RCONTROL: return isZh ? "右Ctrl" : "Right Ctrl";
    case Keyboard::Menu:
    case VK_LMENU: return isZh ? "左Alt" : "Left Alt";
    case VK_RMENU: return isZh ? "右Alt" : "Right Alt";
    case Keyboard::Space: return isZh ? "空格" : "Space";
    case Keyboard::Tab: return "Tab";
    case Keyboard::Return: return isZh ? "回车" : "Enter";
    case Keyboard::CapsLock: return "Caps Lock";
    case Keyboard::Backspace: return isZh ? "退格" : "Backspace";
    case Keyboard::Escape: return "Esc";
    default: break;
    }
    if ((keyCode >= '0' && keyCode <= '9') || (keyCode >= 'A' && keyCode <= 'Z')) {
        return std::string(1, static_cast<char>(keyCode));
    }
    if (keyCode >= Keyboard::F1 && keyCode <= Keyboard::F12) {
        return "F" + std::to_string(keyCode - Keyboard::F1 + 1);
    }
    return {};
}
std::string resolveActionKeyName(
    KeyboardRemappingLayout const* layout,
    std::string_view               action,
    bool                           isZh,
    std::string_view               fallbackEn,
    std::string_view               fallbackZh
) {
    if (!layout) return std::string(isZh ? fallbackZh : fallbackEn);
    Keymapping const& km   = layout->getKeymappingByAction(action);
    auto const&       keys = km.mKeys.get();
    for (int code : keys) {
        if (code == 0) continue;
        if (auto named = formatKeyCodeName(code, isZh); !named.empty()) return named;
    }
    if (!keys.empty()) {
        std::string mapped = static_cast<RemappingLayout const*>(layout)->getMappedKeyName(km);
        if (!mapped.empty()) {
            if (mapped.starts_with("options.") || mapped.starts_with("key.")) {
                auto const lang = getI18n().getCurrentLanguage();
                std::string tr  = getI18n().get(mapped, {}, lang);
                if (!tr.empty()) return tr;
            }
            return mapped;
        }
    }
    return std::string(isZh ? fallbackZh : fallbackEn);
}
std::string formatDisplayCaseKeyCombo(IClientInstance const& client, std::string_view locale) {
    bool const        isZh      = isZhLocale(locale);
    auto const        remapping = client.getOptions().getCurrentKeyboardRemapping();
    std::string const sneak     = resolveActionKeyName(remapping.get(), "key.sneak", isZh, "Left Shift", "左Shift");
    std::string const use       = resolveActionKeyName(remapping.get(), "key.use", isZh, "Right Click", "右键");
    return sneak + " + " + use;
}
size_t countFormatPlaceholders(std::string_view pattern) {
    size_t count = 0;
    for (size_t i = 0; i + 1 < pattern.size(); ++i) {
        if (pattern[i] != '%') continue;
        if (pattern[i + 1] == 's' || pattern[i + 1] == 'd') {
            ++count;
            ++i;
        } else if (pattern[i + 1] >= '1' && pattern[i + 1] <= '9') {
            size_t j = i + 1;
            while (j < pattern.size() && pattern[j] >= '0' && pattern[j] <= '9') ++j;
            if (j + 1 < pattern.size() && pattern[j] == '$' && (pattern[j + 1] == 's' || pattern[j + 1] == 'd')) {
                ++count;
                i = j + 1;
            }
        }
    }
    return count;
}
std::string formatToastArgs(std::string text, std::vector<std::string> const& args) {
    size_t searchFrom = 0;
    for (size_t idx = 0; idx < args.size(); ++idx) {
        std::string const numberedS = "%" + std::to_string(idx + 1) + "$s";
        std::string const numberedD = "%" + std::to_string(idx + 1) + "$d";
        bool              replaced  = false;
        for (std::string const& numbered : {numberedS, numberedD}) {
            size_t pos = 0;
            while ((pos = text.find(numbered, pos)) != std::string::npos) {
                text.replace(pos, numbered.size(), args[idx]);
                pos      += args[idx].size();
                replaced  = true;
            }
        }
        if (replaced) continue;
        size_t bestPos = std::string::npos;
        for (std::string_view marker : {"%s", "%d"}) {
            if (auto pos = text.find(marker, searchFrom); pos != std::string::npos) {
                if (bestPos == std::string::npos || pos < bestPos) bestPos = pos;
            }
        }
        if (bestPos != std::string::npos) {
            text.replace(bestPos, 2, args[idx]);
            searchFrom = bestPos + args[idx].size();
        }
    }
    return text;
}
model::RenderResourceKey makeRenderResourceKey(IClientInstance& client,ScreenContext& screenContext,
    mce::TextureGroup const* group,uint64_t generation) {
    auto buffers=screenContext.tessellator.mBufferResourceService.lock();
    auto* builder=renderDragonFrameBuilder();
    int lighting=builder && builder->isRayTracingEnabled() ? 1 : builder && builder->isDeferredEnabled() ? 2 : 0;
    return {generation,reinterpret_cast<uintptr_t>(&client),reinterpret_cast<uintptr_t>(group),
        reinterpret_cast<uintptr_t>(buffers.get()),reinterpret_cast<uintptr_t>(builder),lighting};
}
model::RenderResourceKey makeRenderResourceKey(MinecraftUIRenderContext& context,uint64_t generation) {
    return makeRenderResourceKey(context.mClient,context.mScreenContext,context.mTextureGroup.get(),generation);
}
bool bindImages(IClientInstance& client,ScreenContext& screen,std::shared_ptr<mce::TextureGroup> const& group) { // cacheMutex held by caller
    auto generation=shooter::worldToken(); if (!generation || !enabled) return false;
    if (!group || !shooter::ownsClient(&client)) return false;
    auto const key=makeRenderResourceKey(client,screen,group.get(),generation);
    if (!enabled || generation!=shooter::worldToken()) return false;
    if (!key.ready()) { releaseTextures(); return false; }
    auto packGeneration=TaczMod::getInstance().gunPacks().generation();
    if (!resourceKey || *resourceKey!=key || boundPackGeneration!=packGeneration) {
        releaseTextures();
        if (boundPackGeneration && boundPackGeneration!=packGeneration) {
            clearTooltipCaches();
            tooltipPackGeneration=0;
            tooltipImages.clear();
            slotIdentities.clear();
            slotWorkbenchIds.clear();
            slotCustomBlockStacks.clear();
        }
        if (world!=generation) {
            marker={};
            loggedTextureUploads=0;
            tooltipUploadFrame.reset();
        }
        world=generation; clientOwner=key.client; resourceKey=key; textureOwner=group;
        boundPackGeneration=packGeneration;
        countAt=-1; ammoGun.clear(); warned=false;
        logger().info("[hud] bind world={} client={} textureGroup={} lighting={} packGen={}",world,clientOwner,key.textures,key.lighting,boundPackGeneration);
    }
    return true;
}
bool bindImages(MinecraftUIRenderContext& context) {
    return bindImages(context.mClient,context.mScreenContext,context.mTextureGroup);
}

tip::SliceStyle tooltipSlice(NinePatchLayer const& layer) {
    auto const& desc=layer.desc.get();
    return {desc.w,desc.e,desc.n,desc.s,{desc.u0,desc.u1,desc.u2,desc.u3},{desc.v0,desc.v1,desc.v2,desc.v3},
        static_cast<std::uint32_t>(layer.excluded)};
}

void captureTooltipBackground(MinecraftUIRenderContext& context,NinePatchLayer const& layer,uint64_t generation) {
    auto const& location=layer.texture->mResourceLocationPtr;
    if (!location) return;
    auto const& path=static_cast<std::string const&>(location->mPath.get());
    auto const slice=tooltipSlice(layer);
    if (path.empty() || !slice.valid()) return;

    auto const key=makeRenderResourceKey(context,generation);
    std::lock_guard lock(cacheMutex);
    if (!enabled || generation!=shooter::worldToken()) return;
    if (!tooltipBackground || tooltipBackground->key!=key || tooltipBackground->background.resourcePath!=path
        || tooltipBackground->background.fs!=location->mFileSystem || tooltipBackground->background.slice!=slice) {
        tooltipBackground=CachedTooltipBackground{key,{path,location->mFileSystem,slice,true}};
    }
}

TooltipBackground activeTooltipBackground(MinecraftUIRenderContext& context) {
    auto const generation=shooter::worldToken();
    IClientInstance& client=context.mClient;
    if (!enabled || !generation || !shooter::ownsClient(&client)) return {};
    auto const key=makeRenderResourceKey(context,generation);
    std::lock_guard lock(cacheMutex);
    if (!enabled || generation!=shooter::worldToken()) return {};
    if (tooltipBackground && tooltipBackground->key!=key) tooltipBackground.reset();
    return tooltipBackground ? tooltipBackground->background : TooltipBackground{};
}

mce::TexturePtr const* matchingTooltipTexture(NinePatchLayer const* layer,TooltipBackground const& style) {
    if (!layer) return nullptr;
    auto const& texture=layer->texture.get();
    auto const& location=texture.mResourceLocationPtr;
    if (location && location->mFileSystem==style.fs && tooltipSlice(*layer)==style.slice
        && static_cast<std::string const&>(location->mPath.get())==style.resourcePath) return &texture;
    return nullptr;
}

bool drawTooltipTexture(MinecraftUIRenderContext& context,tip::NineSliceBatch const& quads,
    mce::TexturePtr const& texture,float alpha) {
    auto const& data=texture.mClientTexture;
    if (!data || !data->mClientTexture.get() || data->mIsMissingTexture==IsMissingTexture::Yes) return false;
    auto const& clientTex=data->mClientTexture.get();
    for (size_t i=0;i<quads.count;++i) {
        auto const& q=quads.quads[i];
        context.drawImage(clientTex,{q.x,q.y},{q.w,q.h},{q.u,q.v},{q.du,q.dv},false);
    }
    context.flushImages(White,alpha,HashedString{"ui_textured_and_glcolor"});
    return true;
}

void drawTooltipRectangle(MinecraftUIRenderContext& context,tip::BoxLayout const& box,float alpha) {
    float const x=box.boxX,y=box.boxY,right=x+box.boxW,bottom=y+box.boxH;
    float const inset=box.scale,borderEdge=2.f*inset;
    context.fillRectangle(RectangleArea{x,right,y,bottom},mce::Color{.06f,.02f,.09f,.95f},alpha);
    mce::Color const border{.31f,0.f,1.f,.55f};
    context.fillRectangle(RectangleArea{x+inset,right-inset,y+inset,y+borderEdge},border,alpha);
    context.fillRectangle(RectangleArea{x+inset,right-inset,bottom-borderEdge,bottom-inset},border,alpha);
    context.fillRectangle(RectangleArea{x+inset,x+borderEdge,y+borderEdge,bottom-borderEdge},border,alpha);
    context.fillRectangle(RectangleArea{right-borderEdge,right-inset,y+borderEdge,bottom-borderEdge},border,alpha);
    context.flushImages(White,alpha,HashedString{"ui_fillColor"});
}

void drawSupportedGuns(MinecraftUIRenderContext& context,pack::AttachmentRichTooltip const& attachment,
    tip::AttachmentGridLayout const& grid,tip::BoxLayout const& box,float alpha) {
    float const bannerY=box.textY+grid.bannerY*box.scale;
    context.fillRectangle(RectangleArea{box.textX,box.textX+box.textW,bannerY,bannerY+tip::SupportBannerHeight*box.scale},
        rgb(0x00B0FF),alpha*(0x8F/255.f));

    std::lock_guard lock(cacheMutex);
    bool const bound=!attachment.supportedGuns.empty() && bindImages(context);
    if (bound) {
        // Inventory and refit can render in multiple UI passes of one game frame.
        IClientInstance& client=context.mClient;
        auto const frame=client.getGameRenderer().mLastFrameTime.get();
        if (tooltipUploadFrame!=frame) {
            tooltipUploadFrame=frame;
            tooltipUploadsRemaining=TooltipUploadsPerFrame;
        }
    }

    struct IconDraw { mce::ClientTexture const* texture; glm::vec2 position; };
    std::vector<IconDraw> icons;
    icons.reserve(attachment.supportedGuns.size());
    float const size=tip::SupportedGunIconSize*box.scale;
    for (size_t i=0;i<attachment.supportedGuns.size();++i) {
        float const x=box.textX+tip::SupportInset*box.scale+(i%tip::SupportedGunColumns)*size;
        float const y=box.textY+(grid.iconsY+(i/tip::SupportedGunColumns)*tip::SupportedGunRowPitch)*box.scale;
        auto const& path=attachment.supportedGuns[i].icon;
        Texture* icon=nullptr;
        if (bound && path && !path->empty()) {
            try { icon=texture(context,*path,&tooltipUploadsRemaining); }
            catch (std::exception const& e) {
                if (!warned.exchange(true)) logger().warn("[hud] tooltip icon failed: {}",e.what());
            }
        }
        auto const data=icon && icon->pointer ? icon->pointer->mClientTexture.get() : nullptr;
        if (data && data->mClientTexture.get() && data->mIsMissingTexture!=IsMissingTexture::Yes)
            icons.push_back({&data->mClientTexture.get(),{x,y}});
        else
            context.fillRectangle(RectangleArea{x,x+size,y,y+size},rgb(0xA9C7DC),alpha*.16f);
    }
    context.flushImages(White,1,HashedString{"ui_fillColor"});
    for (size_t i=0;i<icons.size();++i) {
        context.drawImage(*icons[i].texture,icons[i].position,{size,size},{0,0},{1,1},false);
        if (i+1==icons.size() || icons[i+1].texture!=icons[i].texture)
            context.flushImages(White,alpha,HashedString{"ui_textured_and_glcolor"});
    }
}
using SlotRender=void (InventoryItemRenderer::*)(MinecraftUIRenderContext&,IClientInstance&,UIControl&,int);
static_assert(std::is_same_v<decltype(&InventoryItemRenderer::$render),SlotRender>);
using SlotUpdate=bool (InventoryItemRenderer::*)(IClientInstance&,UIControl&,UIScene const&);
using CollectionVisitor=brstd::function_ref<void(std::string const&,int)>;
static_assert(sizeof(CollectionVisitor)==16 && !std::is_empty_v<CollectionVisitor>);
static_assert(std::is_same_v<decltype(&InventoryItemRenderer::$update),SlotUpdate>);
static_assert(std::is_same_v<decltype(&UIControl::findAllCollectionIndices),void (UIControl::*)(CollectionVisitor)>);
static_assert(std::is_same_v<decltype(&UIControl::findCollectionIndex),int (UIControl::*)(std::string const&) const>);
static_assert(std::is_same_v<decltype(&ContainerScreenController::_getVisualItemStack),ItemStackBase const& (ContainerScreenController::*)(std::string const&,int) const>);
static_assert(std::is_same_v<decltype(&ContainerScreenController::mCursorSlotData),SlotData const& (*)()>);
bool isCustomBlockItem(ItemStackBase const& item) {
    return blockrender::isTaczDecorationItem(item) || blockrender::isCustomBlockGuiItem(item);
}
uint64_t itemNbtRevisionHash(ItemStackBase const& item) {
    return item.mUserData ? item.mUserData->hash() : 0;
}
ItemStack copyCustomBlockStack(ItemStackBase const& full) {
    ItemStack copy;
    copy.reinit(full.getTypeName(), std::max<int>(1, full.mCount), full.getAuxValue());
    if (!copy.isNull() && full.mUserData) {
        copy.setUserData(full.mUserData->clone());
    }
    return copy;
}
std::optional<pack::ItemIdentity> slotIdentity(InventoryItemRenderer const* renderer,UIControl const* owner=nullptr) {
    std::lock_guard lock(cacheMutex);
    auto it=slotIdentities.find(renderer);
    if (it==slotIdentities.end() || !it->second.matches(shooter::worldToken(),reinterpret_cast<uintptr_t>(owner),renderer->mItemInstance->getId(),renderer->mItemInstance->getAuxValue())) return std::nullopt;
    return it->second.identity;
}
std::optional<pack::ResourceId> slotWorkbenchId(InventoryItemRenderer const* renderer,UIControl const* owner=nullptr) {
    std::lock_guard lock(cacheMutex);
    auto it=slotWorkbenchIds.find(renderer);
    if (it==slotWorkbenchIds.end() || !it->second.matches(shooter::worldToken(),reinterpret_cast<uintptr_t>(owner),renderer->mItemInstance->getId(),renderer->mItemInstance->getAuxValue())) return std::nullopt;
    return it->second.blockId;
}
std::optional<ItemStack> slotCustomBlockStack(InventoryItemRenderer const* renderer,UIControl const* owner=nullptr) {
    std::lock_guard lock(cacheMutex);
    auto it=slotCustomBlockStacks.find(renderer);
    if (it==slotCustomBlockStacks.end() || !it->second.matches(shooter::worldToken(),reinterpret_cast<uintptr_t>(owner),renderer->mItemInstance->getId(),renderer->mItemInstance->getAuxValue())) return std::nullopt;
    return it->second.stack;
}
bool refreshSlotIdentity(InventoryItemRenderer& renderer,IClientInstance& client,UIControl& owner,UIScene const& scene) {
    auto generation=shooter::worldToken();
    if (!enabled || !generation || !shooter::ownsClient(&client)) return false;
    pack::SlotIdentitySelection selection;
    std::optional<pack::ResourceId> wbId;
    bool wbAmbiguous=false;
    auto offerWb=[&](int srcId,int srcAux,std::optional<pack::ResourceId> const& id) {
        if (!id || srcId!=renderer.mItemInstance->getId() || srcAux!=renderer.mItemInstance->getAuxValue()) return;
        if (wbAmbiguous) return;
        if (!wbId) wbId=id;
        else if (*wbId!=*id) { wbId.reset(); wbAmbiguous=true; }
    };
    std::optional<ItemStack> cbResolved;
    uint64_t cbHash=0;
    bool cbAmbiguous=false;
    auto const& visual=renderer.mItemInstance.get();
    bool const isWb=workbenchrender::isWorkbenchItem(visual);
    bool const isCb=isCustomBlockItem(visual);
    auto offerCb=[&](ItemStackBase const& full) {
        if (full.isNull() || full.getId()!=visual.getId() || full.getAuxValue()!=visual.getAuxValue()) return;
        if (cbAmbiguous) return;
        uint64_t const h=itemNbtRevisionHash(full);
        if (!cbResolved) {
            cbResolved=copyCustomBlockStack(full);
            cbHash=h;
        } else if (cbHash!=h || !cbResolved->hasSameUserData(full)) {
            cbResolved.reset();
            cbHash=0;
            cbAmbiguous=true;
        }
    };
    std::string sourceCollection,sourceType;
    int sourceIndex=-1,sourceId=0;
    auto view=scene.mScreenView.get();
    auto controller=view ? view->mController.get() : nullptr;
    auto containers=controller && controller->_isContainerScreen() ? static_cast<ContainerScreenController*>(controller) : nullptr;
    // The renderer's control can be below the grid item carrying collection
    // indices. Only walk ancestors, never children/siblings or a hovered slot.
    std::vector<std::vector<pack::SlotCollectionIndex>> levels;
    std::vector<UIControl const*> seen;
    std::shared_ptr<UIControl> ancestor;
    auto current=&owner;
    bool cursorIcon=false;
    for (int depth=0;current && depth<32;++depth) {
        if (std::find(seen.begin(),seen.end(),current)!=seen.end()) break;
        seen.push_back(current);
        cursorIcon=cursorIcon || model::cursorIconControl(current->mName.get());
        std::vector<pack::SlotCollectionIndex> indices;
        // The SDK function_ref callback's int is pointer-like in 26.51. Never
        // use it as an index. String names match the native UI bindings; validate
        // their contents and query the plain, separately checked scalar getter.
        auto collect=[&](std::string const& collection,int) {
            if (!pack::validSlotCollectionIndex(collection,0)) return;
            int index=current->findCollectionIndex(collection);
            if (std::none_of(indices.begin(),indices.end(),[&](auto const& slot){return slot.collection==collection;}))
                indices.push_back({collection,index});
        };
        current->findAllCollectionIndices(collect);
        levels.push_back(std::move(indices));
        if (pack::nearestSlotCollectionLevel(levels)) break;
        ancestor=current->mParent.lock();
        current=ancestor.get();
    }
    auto sourceDepth=pack::nearestSlotCollectionLevel(levels);
    auto visit=[&](std::string const& collection,int index) {
        if (!pack::validSlotCollectionIndex(collection,index)) return;
        ItemStackBase const* full=nullptr;
        if (containers) full=&containers->_getVisualItemStack(collection,index);
        else if (collection=="hotbar_items" && index<9) {
            if (auto player=client.getLocalPlayer()) full=&player->getInventory().getItem(index);
        }
        if (!full || full->isNull()) return;
        if (isWb && workbenchrender::isWorkbenchItem(*full)) {
            offerWb(full->getId(),full->getAuxValue(),nbt::resolvedBlockId(*full));
            sourceCollection=collection; sourceIndex=index; sourceType=full->getTypeName(); sourceId=full->getId();
            return;
        }
        if (isCb) {
            if (isCustomBlockItem(*full)) {
                offerCb(*full);
                sourceCollection=collection; sourceIndex=index; sourceType=full->getTypeName(); sourceId=full->getId();
            }
            return;
        }
        auto fullIdentity=nbt::readItemIdentity(*full);
        bool matched=selection.offer(visual.getId(),visual.getAuxValue(),full->getId(),full->getAuxValue(),fullIdentity);
        if (!matched) return;
        sourceCollection=collection; sourceIndex=index; sourceType=full->getTypeName(); sourceId=full->getId();
    };
    // This is the fully defined SDK function_ref, NOT an opaque placeholder.
    // Nearest collection scope wins, even if unresolved: do not silently fall
    // through to an unrelated outer grid when this slot is empty/ambiguous.
    if (cursorIcon) {
        std::optional<pack::CursorIconSource> group,source;
        std::optional<pack::ResourceId> groupWb,sourceWb;
        bool const splitDragging = containers && containers->mSplitDraggingToPlace;
        bool       offeredCb     = false;
        if (containers) {
            if (auto player=client.getLocalPlayer()) {
                auto const& held=player->mCursorSelectedItemGroup->mItemTemplate.get();
                if (!held.isNull()) {
                    if (!isCb) group=pack::CursorIconSource{held.getId(),held.getAuxValue(),nbt::readItemIdentity(held)};
                    if (isWb && workbenchrender::isWorkbenchItem(held)) groupWb=nbt::resolvedBlockId(held);
                    auto const& slot=ContainerScreenController::mCursorSlotData();
                    if (pack::validSlotCollectionIndex(slot.mCollectionName.get(),slot.mCollectionIndex)) {
                        auto const& full=containers->_getVisualItemStack(slot.mCollectionName.get(),slot.mCollectionIndex);
                        if (!full.isNull()) {
                            if (!isCb) source=pack::CursorIconSource{full.getId(),full.getAuxValue(),nbt::readItemIdentity(full)};
                            if (isWb && workbenchrender::isWorkbenchItem(full)) sourceWb=nbt::resolvedBlockId(full);
                            if (isCb && isCustomBlockItem(held) && isCustomBlockItem(full)
                                && held.getId()==visual.getId() && held.getAuxValue()==visual.getAuxValue()
                                && full.getId()==visual.getId() && full.getAuxValue()==visual.getAuxValue()
                                && held.hasSameUserData(full)) {
                                offerCb(full);
                                offeredCb=true;
                            }
                            sourceCollection=slot.mCollectionName.get(); sourceIndex=slot.mCollectionIndex;
                            sourceType=full.getTypeName(); sourceId=full.getId();
                        }
                    }
                    if (isCb && !offeredCb && splitDragging && isCustomBlockItem(held)
                        && held.getId()==visual.getId() && held.getAuxValue()==visual.getAuxValue()) {
                        offerCb(held);
                    }
                }
            }
        }
        if (isWb && group && group->id==visual.getId() && group->aux==visual.getAuxValue() && groupWb
            && ((source && source->id==visual.getId() && source->aux==visual.getAuxValue() && sourceWb && *groupWb==*sourceWb)
                || (!source && splitDragging))) {
            offerWb(group->id,group->aux,groupWb);
        }
        if (!isCb) {
            auto cursorIdentity=pack::cursorIconIdentity(cursorIcon,bool(containers),visual.getId(),visual.getAuxValue(),group,source,splitDragging);
            if (cursorIdentity && (source || (splitDragging && group))) {
                auto const& ref = source ? *source : *group;
                selection.offer(visual.getId(),visual.getAuxValue(),ref.id,ref.aux,cursorIdentity);
            }
            auto describe=[](std::optional<pack::CursorIconSource> const& item) {
                if (!item) return std::string("empty");
                return std::to_string(item->id)+":"+std::to_string(item->aux)+":"
                    +(item->identity ? std::to_string(int(item->identity->kind))+":"+item->identity->id.toString() : "none");
            };
            std::lock_guard lock(cacheMutex);
            auto key=client.getScreenName()+":"+std::to_string(visual.getId())+":"+std::to_string(visual.getAuxValue())
                +":"+std::to_string(bool(containers))+":"+describe(group)+":"+describe(source);
            if (cursorDiagnostics.take(generation,key))
                logger().info("[item-icons] cursor resolve screen={} controller={} visual={}:{} group={}:{} source={}:{} identity={}",
                    client.getScreenName(),bool(containers),visual.getId(),visual.getAuxValue(),group ? group->id : 0,group ? group->aux : 0,
                    source ? source->id : 0,source ? source->aux : 0,cursorIdentity ? cursorIdentity->id.toString() : "rejected");
        }
    } else if (sourceDepth) for (auto const& slot:levels[*sourceDepth]) visit(slot.collection,slot.index);
    auto identity=isCb ? std::nullopt : selection.identity; // ambiguity fails closed; never use a neighbour's gun
    auto previous=slotIdentity(&renderer,&owner);
    auto previousWb=slotWorkbenchId(&renderer,&owner);
    bool cbChanged=false;
    {
        std::lock_guard lock(cacheMutex);
        if (slotIdentities.size()>8192) slotIdentities.clear();
        slotIdentities[&renderer]={generation,reinterpret_cast<uintptr_t>(&owner),visual.getId(),visual.getAuxValue(),identity};
        if (slotWorkbenchIds.size()>8192) slotWorkbenchIds.clear();
        if (isWb && wbId) slotWorkbenchIds[&renderer]={generation,reinterpret_cast<uintptr_t>(&owner),visual.getId(),visual.getAuxValue(),*wbId};
        else slotWorkbenchIds.erase(&renderer);
        if (slotCustomBlockStacks.size()>8192) slotCustomBlockStacks.clear();
        if (isCb && cbResolved && !cbResolved->isNull()) {
            auto prevIt=slotCustomBlockStacks.find(&renderer);
            if (prevIt==slotCustomBlockStacks.end()
                || !prevIt->second.matches(generation,reinterpret_cast<uintptr_t>(&owner),visual.getId(),visual.getAuxValue())
                || prevIt->second.nbtRevisionHash!=cbHash
                || !prevIt->second.stack.hasSameUserData(*cbResolved)) {
                cbChanged=true;
            }
            slotCustomBlockStacks[&renderer]=SlotCustomBlockBinding{
                generation,reinterpret_cast<uintptr_t>(&owner),visual.getId(),visual.getAuxValue(),cbHash,std::move(*cbResolved)};
        } else {
            cbChanged=slotCustomBlockStacks.erase(&renderer)>0;
        }
        auto key="source:"+client.getScreenName()+":"+sourceCollection+":"+std::to_string(sourceIndex)+":"+(identity ? identity->id.toString() : "none");
        if (!cursorIcon && identity && iconDiagnostics.insert(key).second)
            logger().info("[item-icons] source screen={} collection={}[{}] type={} runtimeId={} renderItemId={} copyId={} copyNBT={} copyIdentity={} fullIdentity={}",
                client.getScreenName(),sourceCollection,sourceIndex,sourceType,sourceId,renderer.mItemId,visual.getId(),bool(visual.mUserData),
                nbt::readItemIdentity(visual).has_value(),identity->id.toString());
    }
    return previous!=identity || previousWb!=wbId || cbChanged;
}
bool slotTextureReady(std::string const& path,bool allowUpload) { // cacheMutex held by caller
    auto const packGeneration=TaczMod::getInstance().gunPacks().generation();
    if (boundPackGeneration && boundPackGeneration!=packGeneration) {
        auto bytes=TaczMod::getInstance().gunPacks().readFile(path,pack::ResourceLookup::Direct);
        int w=0,h=0,n=0;
        return bytes && bytes->size()<=static_cast<size_t>(std::numeric_limits<int>::max())
            && stbi_info_from_memory(reinterpret_cast<stbi_uc const*>(bytes->data()),static_cast<int>(bytes->size()),&w,&h,&n)!=0
            && w>=1 && h>=1 && w<=8192 && h<=8192;
    }
    if (auto it=images.find(path);it!=images.end()) {
        if (it->second.failed) return false;
        auto const* data=it->second.pointer ? it->second.pointer->mClientTexture.get() : nullptr;
        return data && data->mClientTexture.get() && data->mIsMissingTexture!=IsMissingTexture::Yes;
    }
    if (allowUpload) {
        if (auto group=textureOwner.lock()) return iconTexture(*group,path)!=nullptr;
    }
    auto bytes=TaczMod::getInstance().gunPacks().readFile(path,pack::ResourceLookup::Direct);
    int w=0,h=0,n=0;
    bool ok=bytes && bytes->size()<=static_cast<size_t>(std::numeric_limits<int>::max())
        && stbi_info_from_memory(reinterpret_cast<stbi_uc const*>(bytes->data()),static_cast<int>(bytes->size()),&w,&h,&n)!=0
        && w>=1 && h>=1 && w<=8192 && h<=8192;
    if (!ok) {
        auto& failed=images.try_emplace(path).first->second;
        failed.failed=true;
        logger().warn("[hud] missing or invalid slot image {}; falling back to native slot",path);
    }
    return ok;
}
bool slotHasIcon(InventoryItemRenderer const* renderer,bool allowUpload=false) {
    auto identity=slotIdentity(renderer);
    if (!identity) return false;
    auto path=pack::itemIcon(TaczMod::getInstance().gunPacks(),*identity);
    if (!path || path->empty()) return false;
    std::lock_guard lock(cacheMutex);
    return slotTextureReady(*path,allowUpload);
}
using CloneSlot=std::shared_ptr<UICustomRenderer> (InventoryItemRenderer::*)() const;
static_assert(std::is_same_v<decltype(&InventoryItemRenderer::$clone),CloneSlot>);
LL_TYPE_INSTANCE_HOOK(PackSlotClone,ll::memory::HookPriority::Normal,InventoryItemRenderer,&InventoryItemRenderer::$clone,std::shared_ptr<UICustomRenderer>) {
    auto result=origin();
    if (result && enabled && shooter::worldToken()) {
        // This native override clones InventoryItemRenderer, not an arbitrary
        // renderer. Copy values only; the clone must resolve its own owner at render.
        auto clone=static_cast<InventoryItemRenderer*>(result.get());
        std::lock_guard lock(cacheMutex);
        auto it=slotIdentities.find(this);
        if (it!=slotIdentities.end() && it->second.matches(shooter::worldToken(),0,mItemInstance->getId(),mItemInstance->getAuxValue())) {
            auto binding=it->second; binding.owner=0; slotIdentities[clone]=std::move(binding);
        }
        auto wbIt=slotWorkbenchIds.find(this);
        if (wbIt!=slotWorkbenchIds.end() && wbIt->second.matches(shooter::worldToken(),0,mItemInstance->getId(),mItemInstance->getAuxValue())) {
            auto binding=wbIt->second; binding.owner=0; slotWorkbenchIds[clone]=std::move(binding);
        }
        auto cbIt=slotCustomBlockStacks.find(this);
        if (cbIt!=slotCustomBlockStacks.end() && cbIt->second.matches(shooter::worldToken(),0,mItemInstance->getId(),mItemInstance->getAuxValue())) {
            auto binding=cbIt->second; binding.owner=0; slotCustomBlockStacks.insert_or_assign(clone,std::move(binding));
        }
    }
    return result;
}
LL_TYPE_INSTANCE_HOOK(PackSlotUpdate,ll::memory::HookPriority::Normal,InventoryItemRenderer,&InventoryItemRenderer::$update,bool,
    IClientInstance& client,UIControl& owner,UIScene const& scene) {
    ++tooltipSlotUpdateCalls; // comparison: raw entry count, independent of item matching
    bool changed=origin(client,owner,scene);
    bool identityChanged=refreshSlotIdentity(*this,client,owner,scene);
    // A drawImage/flushImages call is immediate, not persistent mesh content.
    // Keep these custom slots dirty so native UI caching never replays an empty mesh.
    return changed || identityChanged || (enabled && shooter::worldToken() && shooter::ownsClient(&client)
        && (workbenchrender::isWorkbenchItem(mItemInstance.get())
            || isCustomBlockItem(mItemInstance.get()) || slotHasIcon(this)));
}
static_assert(std::is_same_v<decltype(&InventoryItemRenderer::$getNumRenderPasses),int (InventoryItemRenderer::*)() const>);
LL_TYPE_INSTANCE_HOOK(PackSlotPasses,ll::memory::HookPriority::Normal,InventoryItemRenderer,&InventoryItemRenderer::$getNumRenderPasses,int) {
    if (enabled && shooter::worldToken()
        && (workbenchrender::isWorkbenchItem(mItemInstance.get())
            || isCustomBlockItem(mItemInstance.get()) || slotHasIcon(this))) return 1;
    return origin();
}
static_assert(std::is_same_v<decltype(&InventoryItemRenderer::$getBatchType),UIBatchType (InventoryItemRenderer::*)() const>);
LL_TYPE_INSTANCE_HOOK(PackSlotBatch,ll::memory::HookPriority::Normal,InventoryItemRenderer,&InventoryItemRenderer::$getBatchType,UIBatchType) {
    auto native=origin();
    if (!enabled || !shooter::worldToken()) return native;
    if (workbenchrender::isWorkbenchItem(mItemInstance.get()) || isCustomBlockItem(mItemInstance.get()))
        return UIBatchType::Default;
    auto identity=slotIdentity(this);
    {
        std::lock_guard lock(cacheMutex);
        auto key="batch-entry:"+std::to_string(mItemId)+":"+(identity ? identity->id.toString() : "none");
        if (iconDiagnostics.size()<128 && iconDiagnostics.insert(key).second)
            logger().info("[item-icons] batch-entry itemId={} count={} identity={} native={}",mItemId,mItemInstance->mCount,identity ? identity->id.toString() : "none",static_cast<int>(native));
    }
    auto path=identity ? pack::itemIcon(TaczMod::getInstance().gunPacks(),*identity) : std::nullopt;
    if (!path || path->empty()) return native;
    // Flat items normally enter an atlas SharedMesh batch. That path does not
    // call render(), and binding a standalone PNG inside it would be wrong.
    // Use the engine's uncached custom-render path only for our pack-slot items
    // whose PNG can actually load, keeping broken/missing PNGs on native sprites.
    std::lock_guard lock(cacheMutex);
    if (!slotTextureReady(*path,true)) {
        if (iconDiagnostics.insert("batch-failed:"+*path).second)
            logger().warn("[item-icons] batch fallback id={} path={} native={}",identity->id.toString(),*path,static_cast<int>(native));
        return native;
    }
    if (iconDiagnostics.insert("batch:"+identity->id.toString()).second)
        logger().info("[item-icons] batch id={} native={} selected=Default world={}",identity->id.toString(),static_cast<int>(native),shooter::worldToken());
    return UIBatchType::Default;
}
float effectiveControlAlpha(UIControl const& owner) {
    float alpha=1.f;
    std::array<UIControl const*,32> seen{};
    std::shared_ptr<UIControl> ancestor;
    auto current=&owner;
    for (size_t depth=0;current && depth<seen.size();++depth) {
        auto end=seen.begin()+depth;
        if (std::find(seen.begin(),end,current)!=end) break;
        seen[depth]=current;
        float controlAlpha=current->mAlpha;
        if (std::isfinite(controlAlpha)) alpha*=std::clamp(controlAlpha,0.f,1.f);
        ancestor=current->mParent.lock();
        current=ancestor.get();
    }
    return alpha;
}
LL_TYPE_INSTANCE_HOOK(PackSlotIcon,ll::memory::HookPriority::Normal,InventoryItemRenderer,&InventoryItemRenderer::$render,void,
    MinecraftUIRenderContext& context,IClientInstance& client,UIControl& owner,int pass) {
    // This common slot renderer serves hotbar/inventory/container slots. No
    // by-value UIItemRenderInfo, RenderMetadata or function_ref placeholder hooks.
    if (pass>0 && enabled && shooter::worldToken() && shooter::ownsClient(&client) && !mHidingIcon) {
        if (workbenchrender::isWorkbenchItem(mItemInstance.get())
            || isCustomBlockItem(mItemInstance.get()) || slotHasIcon(this)) return; // flat PNG has no native mesh/glint passes
    }
    if (enabled && shooter::worldToken() && shooter::ownsClient(&client)) {
        std::lock_guard lock(cacheMutex);
        auto key="render-entry:"+client.getScreenName()+":"+std::to_string(pass)+":"+std::to_string(mHidingIcon);
        if (iconDiagnostics.size()<128 && iconDiagnostics.insert(key).second)
            logger().info("[item-icons] render-entry screen={} pass={} hidden={}",client.getScreenName(),pass,mHidingIcon);
    }
    if (enabled && !pass && shooter::worldToken() && shooter::ownsClient(&client) && !mHidingIcon) {
        try {
            if (isCustomBlockItem(mItemInstance.get())) {
                float alpha=effectiveControlAlpha(owner);
                if (alpha<=0.f) return;
                auto resolvedStack=slotCustomBlockStack(this,&owner);
                if (!resolvedStack) {
                    refreshSlotIdentity(*this,client,owner,context.mCurrentScene);
                    resolvedStack=slotCustomBlockStack(this,&owner);
                }
                ItemStackBase const& drawStack=resolvedStack
                    ? static_cast<ItemStackBase const&>(*resolvedStack)
                    : mItemInstance.get();
                owner._setCachedPosition();
                auto pos=owner.mCachedPosition.get(),size=owner.mSize.get();
                if (size.x>0 && size.y>0 && blockrender::drawGuiIcon(context,drawStack,pos,size,alpha)) return;
            }
            if (workbenchrender::isWorkbenchItem(mItemInstance.get())) {
                float alpha=effectiveControlAlpha(owner);
                if (alpha<=0.f) return;
                auto blockId=slotWorkbenchId(this,&owner);
                if (!blockId) {
                    refreshSlotIdentity(*this,client,owner,context.mCurrentScene);
                    blockId=slotWorkbenchId(this,&owner);
                }
                auto const resolved=blockId.value_or(
                    gun::workbench::defaultPackBlockIdForBlockName(mItemInstance->getTypeName()));
                owner._setCachedPosition();
                auto pos=owner.mCachedPosition.get(),size=owner.mSize.get();
                if (size.x>0 && size.y>0 && workbenchrender::drawGuiIcon(context,resolved,pos,size,alpha)) return;
            }
            auto identity=slotIdentity(this,&owner);
            if (!identity) {
                refreshSlotIdentity(*this,client,owner,context.mCurrentScene);
                identity=slotIdentity(this,&owner);
            }
            auto path=identity ? pack::itemIcon(TaczMod::getInstance().gunPacks(),*identity) : std::nullopt;
            {
                std::lock_guard lock(cacheMutex);
                auto key="entry:"+client.getScreenName()+":"+(identity ? identity->id.toString() : "none");
                if (iconDiagnostics.size()<128 && iconDiagnostics.insert(key).second)
                    logger().info("[item-icons] entry screen={} id={} slot={}",client.getScreenName(),identity ? identity->id.toString() : "none",path.value_or("missing"));
            }
            if (path) {
                float alpha=effectiveControlAlpha(owner);
                if (alpha<=0.f) return;
                std::lock_guard lock(cacheMutex);
                if (bindImages(context)) {
                    owner._setCachedPosition();
                    auto pos=owner.mCachedPosition.get(),size=owner.mSize.get();
                    if (size.x>0 && size.y>0 && image(context,*path,pos,size,White,alpha)) {
                        if (iconScreens.insert(client.getScreenName()+":"+*path).second) logger().info("[item-icons] rendered screen={} path={} pos=({}, {}) size=({}, {})",
                            client.getScreenName(),*path,pos.x,pos.y,size.x,size.y);
                        auto count=++iconDrawCounts[client.getScreenName()+":"+*path];
                        if (count==1 || count==120 || count==1200) logger().info("[item-icons] redraw screen={} path={} draws={}",client.getScreenName(),*path,count);
                        return;
                    }
                }
                if (iconDiagnostics.insert("failed:"+client.getScreenName()+":"+*path).second)
                    logger().warn("[item-icons] paint failed screen={} path={}; native fallback",client.getScreenName(),*path);
            }
        } catch (std::exception const& e) { if (!warned.exchange(true)) logger().warn("[item-icons] {}; using native placeholder",e.what()); }
    }
    origin(context,client,owner,pass);
}
using FlyingDraw=void (*)(MinecraftUIRenderContext&,IClientInstance&,ui::FlyingItem&,float,float,float,float,int);
static_assert(std::is_same_v<decltype(&FlyingItemRenderer::_renderGuiIcon),FlyingDraw>);
// LL26.60.9 still declares an extra transparency parameter. Keep that SDK
// assertion above so an upstream correction requires review. The direct caller in
// 1.26.51.01 (RVA 0x55689c7 -> 0x5568a30) passes x in xmm3, then y/scale/int
// zOrder at caller rsp+20/+28/+30. The callee reads precisely these 7 arguments
// and supplies constant transparency=1 to renderGuiItemNew. See ITEMS-0.3.33.md.
// Cast the SDK symbol's ADDRESS only; neither detour nor trampoline may call the
// erroneous 8-argument declaration. No RVA-based installation or invented alpha.
using NativeFlyingDraw=void (*)(MinecraftUIRenderContext&,IClientInstance&,ui::FlyingItem&,float,float,float,int);
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wcast-function-type-mismatch"
#endif
LL_TYPE_STATIC_HOOK(PackFlyingIcon,ll::memory::HookPriority::Normal,FlyingItemRenderer,
    reinterpret_cast<NativeFlyingDraw>(&FlyingItemRenderer::_renderGuiIcon),void,
    MinecraftUIRenderContext& context,IClientInstance& client,ui::FlyingItem& item,float x,float y,float scale,int zOrder) {
    auto size=model::flyingIconSize(x,y,scale);
    if (enabled && shooter::worldToken() && shooter::ownsClient(&client)) try {
        if (size && isCustomBlockItem(item.item.get())
            && blockrender::drawGuiIcon(context,item.item.get(),{x,y},{*size,*size},1.0f)) {
            return;
        }
        if (size && workbenchrender::isWorkbenchItem(item.item.get())
            && workbenchrender::drawGuiIcon(context,item.item.get(),{x,y},{*size,*size},1.0f)) {
            return;
        }
        auto identity=nbt::readItemIdentity(item.item.get());
        auto path=identity ? pack::itemIcon(TaczMod::getInstance().gunPacks(),*identity) : std::nullopt;
        if (path && size) {
            std::lock_guard lock(cacheMutex);
            if (bindImages(context) && image(context,*path,{x,y},{*size,*size},White,1.0f)) {
                if (iconDiagnostics.insert("flying:"+client.getScreenName()+":"+*path).second)
                    logger().info("[item-icons] flying rendered screen={} identity={} x={} y={} scale={} zOrder={}",client.getScreenName(),identity->id.toString(),x,y,scale,zOrder);
                return;
            }
        }
    } catch (std::exception const& e) { if (!warned.exchange(true)) logger().warn("[item-icons] flying fallback: {}",e.what()); }
    origin(context,client,item,x,y,scale,zOrder);
}
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
static_assert(std::is_same_v<decltype(&PackFlyingIcon::detour),NativeFlyingDraw>);

using GuiItemDraw=void (ItemRenderer::*)(BaseActorRenderContext&,ItemStack const&,int,float,float,bool,float,float,float,int);
using GuiItemChunkDraw=void (ItemRenderer::*)(BaseActorRenderContext&,ItemRenderChunkType,ItemStack const&,
    float,float,float,float,float,int,bool,int,std::optional<TextureUVCoordinateSet> const&);
using SharedMeshBatchHook=void (MinecraftUIRenderContext::*)(ComponentRenderBatch&);
static_assert(std::is_same_v<decltype(&ItemRenderer::renderGuiItemNew),GuiItemDraw>);
static_assert(std::is_same_v<decltype(&ItemRenderer::renderGuiItemInChunk),GuiItemChunkDraw>);
static_assert(std::is_same_v<decltype(&MinecraftUIRenderContext::$beginSharedMeshBatch),SharedMeshBatchHook>);
static_assert(std::is_same_v<decltype(&MinecraftUIRenderContext::$endSharedMeshBatch),SharedMeshBatchHook>);
// The 26.60.9 SDK declares an empty enum. Lamium submits flat atlas.items icons as chunk 2.
constexpr auto FlatItemChunk=static_cast<ItemRenderChunkType>(2);

enum class DeferredIconKind : uint8_t { PackItem, CustomBlock, Workbench };
struct DeferredGuiIcon {
    DeferredIconKind   kind = DeferredIconKind::PackItem;
    pack::ItemIdentity identity{};
    std::string        path;
    ItemStack          customStack{};
    float              x,y,scale,alpha;
    int                zOrder;
};
struct GuiIconBatch {
    MinecraftUIRenderContext* context;
    ComponentRenderBatch const* nativeBatch;
    uint64_t world;
    float alpha;
    int depth;
    std::optional<model::RenderResourceKey> resources;
    std::vector<DeferredGuiIcon> icons;
};
// cacheMutex also lets world teardown clear render-thread queues from the client thread.
std::map<DWORD,std::vector<GuiIconBatch>> guiIconBatches;
std::atomic<bool> guiIconBatchReady{false};
bool guiItemHook=false,guiItemChunkHook=false,guiBatchBeginHook=false,guiBatchEndHook=false;

bool validGuiIconGeometry(float x,float y,float scale) {
    float const size=16.f*scale;
    return size>0 && std::isfinite(size) && std::isfinite(x) && std::isfinite(y)
        && std::isfinite(x+size) && std::isfinite(y+size);
}
float guiIconUnit(float value,float nanValue) {
    return std::isnan(value) ? nanValue : std::clamp(value,0.f,1.f);
}
void logGuiIconDraw(char const* path,pack::ItemIdentity const& identity,int zOrder,int batchDepth) noexcept {
    if (loggedGuiIcon) return;
    loggedGuiIcon=true;
    try {
        constexpr std::array kinds{"gun","ammo","attachment"};
        logger().info("[gui-icon] first draw path={} kind={} id={} zOrder={} depth={}",path,
            kinds[static_cast<size_t>(identity.kind)],identity.id.toString(),zOrder,batchDepth);
    } catch (...) {}
}

bool drawDirectGuiIcon(ScreenContext& screen,mce::MaterialPtr const& material,mce::TexturePtr const& texture,
    float x,float y,float scale,float alpha,float light) {
    // Use independent geometry and the caller's UI matrices. The screen tessellator can be in use by a batch.
    Tessellator quad(screen.tessellator.mBufferResourceService);
    quad.begin({},mce::PrimitiveMode::QuadList,4,false);
    quad.color(1,1,1,1);
    float const size=16.f*scale;
    quad.mNextUV[0]=glm::vec2{0,1}; quad.vertex(x,y+size,0);
    quad.mNextUV[0]=glm::vec2{1,1}; quad.vertex(x+size,y+size,0);
    quad.mNextUV[0]=glm::vec2{1,0}; quad.vertex(x+size,y,0);
    quad.mNextUV[0]=glm::vec2{0,0}; quad.vertex(x,y,0);
    auto mesh=quad.end(Tessellator::UploadMode::Buffered,"tacz gui item icon",SupplementaryFieldAutoGenerationMode::None);
    if (!mesh.isValid()) return false;

    ShaderColor& shader=screen.currentShaderColor;
    struct RestoreColor {
        ShaderColor& shader;
        mce::Color previous;
        ~RestoreColor() { shader.color=previous; shader.dirty=true; }
    } const restore{shader,shader.color};
    shader.color=mce::Color{light,light,light,alpha};
    shader.dirty=true;
    mesh.renderMesh(screen,material,texture,0,4,OffscreenCaptureDescription{},nullptr);
    return true;
}

LL_TYPE_INSTANCE_HOOK(PackGuiItem,ll::memory::HookPriority::Normal,ItemRenderer,&ItemRenderer::renderGuiItemNew,void,
    BaseActorRenderContext& context,ItemStack const& item,int frame,float x,float y,bool foil,float transparency,float light,float scale,int zOrder) {
    IClientInstance& client=context.mClientInstance;
    if (enabled && shooter::ownsClient(&client) && validGuiIconGeometry(x,y,scale)) try {
        if (isCustomBlockItem(item)) {
            if (foil) return;
            if (blockrender::drawGuiQuad(context,item,x,y,scale,guiIconUnit(transparency,0),guiIconUnit(light,1))) return;
        }
        if (workbenchrender::isWorkbenchItem(item)) {
            if (foil) return;
            if (workbenchrender::drawGuiQuad(context,item,x,y,scale,guiIconUnit(transparency,0),guiIconUnit(light,1))) return;
        }
        auto identity=nbt::readItemIdentity(item);
        auto path=identity ? pack::itemIcon(TaczMod::getInstance().gunPacks(),*identity) : std::nullopt;
        if (path) {
            std::lock_guard lock(cacheMutex);
            ScreenContext& screen=context.mScreenContext;
            auto group=client.getTextureGroup();
            if (bindImages(client,screen,group)) {
                auto const* icon=iconTexture(*group,*path);
                if (icon) {
                    mce::MaterialPtr const material(mce::RenderMaterialGroup::common(),HashedString{"ui_textured_and_glcolor"});
                    if (material.mRenderMaterialInfoPtr) {
                        if (foil) return;
                        if (drawDirectGuiIcon(screen,material,*icon,x,y,scale,guiIconUnit(transparency,0),guiIconUnit(light,1))) {
                            logGuiIconDraw("direct",*identity,zOrder,zOrder);
                            return;
                        }
                    }
                }
            }
        }
    } catch (...) {}
    origin(context,item,frame,x,y,foil,transparency,light,scale,zOrder);
}

LL_TYPE_INSTANCE_HOOK(PackGuiItemChunk,ll::memory::HookPriority::Normal,ItemRenderer,&ItemRenderer::renderGuiItemInChunk,void,
    BaseActorRenderContext& context,ItemRenderChunkType chunk,ItemStack const& item,float x,float y,float light,float alpha,
    float scale,int frame,bool allowAnimation,int zOrder,std::optional<TextureUVCoordinateSet> const& customUv) {
    if (guiIconBatchReady && enabled && chunk==FlatItemChunk && shooter::worldToken() && validGuiIconGeometry(x,y,scale)) try {
        bool const isCb = isCustomBlockItem(item);
        bool const isWb = !isCb && workbenchrender::isWorkbenchItem(item);
        if (isCb || isWb) {
            std::lock_guard lock(cacheMutex);
            if (auto it=guiIconBatches.find(GetCurrentThreadId());it!=guiIconBatches.end()) {
                auto& batch=it->second.back();
                auto& ui=*batch.context;
                IClientInstance& client=context.mClientInstance;
                ScreenContext& screen=context.mScreenContext;
                if (batch.world==shooter::worldToken() && &static_cast<IClientInstance&>(ui.mClient)==&client
                    && &static_cast<ScreenContext&>(ui.mScreenContext)==&screen && bindImages(ui)
                    && (!batch.resources || batch.resources==resourceKey)) {
                    ItemStack copied = copyCustomBlockStack(item);
                    if (!copied.isNull()) {
                        DeferredGuiIcon entry;
                        entry.kind        = isCb ? DeferredIconKind::CustomBlock : DeferredIconKind::Workbench;
                        entry.customStack = std::move(copied);
                        entry.x           = x;
                        entry.y           = y;
                        entry.scale       = scale;
                        entry.alpha       = guiIconUnit(alpha*batch.alpha,0);
                        entry.zOrder      = zOrder;
                        batch.icons.push_back(std::move(entry));
                        batch.resources=resourceKey;
                        return;
                    }
                }
            }
        }
        auto identity=nbt::readItemIdentity(item);
        auto path=identity ? pack::itemIcon(TaczMod::getInstance().gunPacks(),*identity) : std::nullopt;
        if (path) {
            std::lock_guard lock(cacheMutex);
            if (auto it=guiIconBatches.find(GetCurrentThreadId());it!=guiIconBatches.end()) {
                auto& batch=it->second.back();
                auto& ui=*batch.context;
                IClientInstance& client=context.mClientInstance;
                ScreenContext& screen=context.mScreenContext;
                if (batch.world==shooter::worldToken() && &static_cast<IClientInstance&>(ui.mClient)==&client
                    && &static_cast<ScreenContext&>(ui.mScreenContext)==&screen && bindImages(ui)
                    && (!batch.resources || batch.resources==resourceKey) && iconTexture(*ui.mTextureGroup,*path)) {
                    DeferredGuiIcon entry;
                    entry.kind     = DeferredIconKind::PackItem;
                    entry.identity = std::move(*identity);
                    entry.path     = std::move(*path);
                    entry.x        = x;
                    entry.y        = y;
                    entry.scale    = scale;
                    entry.alpha    = guiIconUnit(alpha*batch.alpha,0);
                    entry.zOrder   = zOrder;
                    batch.icons.push_back(std::move(entry));
                    batch.resources=resourceKey;
                    return;
                }
            }
        }
    } catch (...) {}
    origin(context,chunk,item,x,y,light,alpha,scale,frame,allowAnimation,zOrder,customUv);
}

LL_TYPE_INSTANCE_HOOK(PackGuiBatchBegin,ll::memory::HookPriority::Normal,MinecraftUIRenderContext,
    &MinecraftUIRenderContext::$beginSharedMeshBatch,void,ComponentRenderBatch& renderBatch) {
    origin(renderBatch);
    if (!guiIconBatchReady || !enabled) return;
    try {
        std::lock_guard lock(cacheMutex);
        auto const generation=shooter::worldToken();
        IClientInstance& client=mClient;
        if (!enabled || !generation || !shooter::ownsClient(&client)) return;
        auto const& key=renderBatch.mBatchKey.get();
        auto const thread=GetCurrentThreadId();
        auto& stack=guiIconBatches[thread];
        try { stack.push_back({this,&renderBatch,generation,key.mAlpha,key.mDepth,{}, {}}); }
        catch (...) { guiIconBatches.erase(thread); }
    } catch (...) {}
}

LL_TYPE_INSTANCE_HOOK(PackGuiBatchEnd,ll::memory::HookPriority::Normal,MinecraftUIRenderContext,
    &MinecraftUIRenderContext::$endSharedMeshBatch,void,ComponentRenderBatch& renderBatch) {
    origin(renderBatch);
    if (!guiIconBatchReady || !enabled) return;
    try {
        std::lock_guard lock(cacheMutex);
        auto it=guiIconBatches.find(GetCurrentThreadId());
        if (it==guiIconBatches.end()) return;
        auto& stack=it->second;
        if (stack.back().context!=this || stack.back().nativeBatch!=&renderBatch) return;
        auto batch=std::move(stack.back());
        stack.pop_back();
        if (stack.empty()) guiIconBatches.erase(it);
        if (batch.icons.empty() || batch.world!=shooter::worldToken() || !bindImages(*this) || batch.resources!=resourceKey) return;

        // Equal z-order uses the caller's submission order, usually at the batch's depth.
        std::stable_sort(batch.icons.begin(),batch.icons.end(),[](auto const& a,auto const& b){return a.zOrder<b.zOrder;});
        for (auto const& icon:batch.icons) try {
            float const size=16.f*icon.scale;
            if (icon.kind==DeferredIconKind::CustomBlock) {
                blockrender::drawGuiIcon(*this,icon.customStack,{icon.x,icon.y},{size,size},icon.alpha);
            } else if (icon.kind==DeferredIconKind::Workbench) {
                workbenchrender::drawGuiIcon(*this,icon.customStack,{icon.x,icon.y},{size,size},icon.alpha);
            } else if (image(*this,icon.path,{icon.x,icon.y},{size,size},White,icon.alpha)) {
                logGuiIconDraw("batch",icon.identity,icon.zOrder,batch.depth);
            }
        } catch (...) {}
    } catch (...) {}
}

using TooltipFontSignature=void (Font::*)(ScreenContext&,std::string_view,float,float,mce::Color const&,bool,bool,bool,mce::MaterialPtr const*,int,bool,float,mce::Color const&,mce::Color const&,float,float,OffscreenCaptureDescription const&,bool);
static_assert(std::is_same_v<decltype(&Font::$drawCached),TooltipFontSignature>);
static_assert(std::is_same_v<decltype(&HoverTextRenderer::$render),void (HoverTextRenderer::*)(MinecraftUIRenderContext&,IClientInstance&,UIControl&,int)>);
static_assert(std::is_same_v<decltype(&HoverTextRenderer::$update),bool (HoverTextRenderer::*)(IClientInstance&,UIControl&,UIScene const&)>);
// Observation only. Count before every guard/match/origin, including when the
// existing attachment renderer is using its fallback. Never mutate hover caches.
LL_TYPE_INSTANCE_HOOK(PackTooltipUpdate,ll::memory::HookPriority::Normal,HoverTextRenderer,&HoverTextRenderer::$update,bool,
    IClientInstance& client,UIControl& owner,UIScene const& scene) {
    ++tooltipUpdateCalls;
    if (tooltipDiagUntil.load(std::memory_order_relaxed))
        tooltipTrace("update-entry",owner.mName.get(),shooter::tooltipShiftHeld(),reinterpret_cast<uintptr_t>(&owner));
    return origin(client,owner,scene);
}
LL_TYPE_INSTANCE_HOOK(PackTooltipFont,ll::memory::HookPriority::Normal,Font,&Font::$drawCached,void,
    ScreenContext& screen,std::string_view str,float x,float y,mce::Color const& color,bool ignore,bool darken,bool symbol,
    mce::MaterialPtr const* material,int caret,bool shadow,float padding,mce::Color const& reset,mce::Color const& dark,
    float outline,float caretY,OffscreenCaptureDescription const& capture,bool normals) {
    if (auto* sample=tooltipStyleFontSample; sample && !str.empty() && sample->count<sample->draws.size()) {
        auto& draw=sample->draws[sample->count++];
        draw={str.size(),{},x,y,color,reset,dark,shadow,darken,padding,getWrapHeight(),getScaleFactor(),std::nullopt};
        std::copy_n(str.begin(),std::min(str.size(),draw.prefix.size()),draw.prefix.begin());
        if (str.size()<=TooltipStyleMaxTextBytes) draw.widthAtOne=getLineLength(str,1,symbol);
    }
    if (tooltipRendering && tooltipDiagUntil.load(std::memory_order_relaxed)) tooltipTrace("font","drawCached",shooter::tooltipShiftHeld());
    if (tooltipRendering && tooltipImages.empty() && shooter::worldToken()) {
        std::lock_guard lock(cacheMutex);
        if (tooltipWorld==shooter::worldToken()) for (auto const& [text,icons]:tooltipIcons) {
            auto lines=pack::tooltipAmmoIconLines(str,text); if (lines.empty()) continue;
            float const stepY=getWrapHeight()+padding;
            size_t const count=std::min(lines.size(),icons.size());
            for (size_t i=0;i<count;++i) {
                if (!icons[i].empty()) {
                    tooltipImages.push_back(TooltipImage{x,y+static_cast<float>(lines[i])*stepY,icons[i]});
                }
            }
            if (iconDiagnostics.insert("tooltip-spacing").second)
                logger().info("[item-tooltip] native wrapHeight={} padding={} (unchanged: background measurement must match text)",getWrapHeight(),padding);
            break;
        }
    }
    origin(screen,str,x,y,color,ignore,darken,symbol,material,caret,shadow,padding,reset,dark,outline,caretY,capture,normals);
}
LL_TYPE_INSTANCE_HOOK(PackTooltipPaint,ll::memory::HookPriority::Normal,HoverTextRenderer,&HoverTextRenderer::$render,void,
    MinecraftUIRenderContext& context,IClientInstance& client,UIControl& owner,int pass) {
    TooltipStyleFontScope isolate(nullptr);
    auto const generation=shooter::worldToken();
    if (!enabled || !generation || !shooter::ownsClient(&client)) { origin(context,client,owner,pass); return; }
    auto const* layer=mLayer.get();
    if (layer) captureTooltipBackground(context,*layer,generation);
    bool shift=shooter::tooltipShiftHeld();
    tooltipTrace("render",owner.mName.get(),shift,reinterpret_cast<uintptr_t>(&owner));
    // Resolve the original, unwrapped content before native cached formatting.
    // Keep only value strings; never retain a stack, control or renderer pointer.
    auto const& packs=TaczMod::getInstance().gunPacks();
    auto const packGeneration=packs.generation();
    bool const showId=currentShowTaczId();
    std::shared_ptr<CachedAttachmentTooltip> attachment;
    {
        std::lock_guard lock(cacheMutex);
        if (tooltipWorld==generation && tooltipPackGeneration==packGeneration && tooltipShowTaczId==showId) {
            if (auto it=attachmentTooltips.find(mContent.get());it!=attachmentTooltips.end()) {
                attachment=it->second;
                attachment->lastUsed=++attachmentTooltipUse;
            }
        }
    }
    if (!attachment) {
        if (auto decodedId=pack::decodeTooltipIdentityMarker(mContent.get()); decodedId && packs.attachment(*decodedId)) {
            {
                std::lock_guard lock(cacheMutex);
                if (tooltipWorld==generation && tooltipPackGeneration==packGeneration && tooltipShowTaczId==showId) {
                    if (auto it=attachmentTooltipsById.find(*decodedId);it!=attachmentTooltipsById.end()) {
                        attachment=it->second;
                        attachment->lastUsed=++attachmentTooltipUse;
                    }
                }
            }
            if (!attachment) {
                auto const locale=getI18n().getCurrentLanguage()->getFullLanguageCode();
                auto rebuilt=pack::buildAttachmentTooltip(packs,*decodedId,locale,{},{},{},false);
                rebuilt.upperLines.front()+=pack::tooltipIdentityMarker(decodedId->toString());
                if (showId) {
                    rebuilt.lowerLines.push_back("§r§8" + decodedId->toString() + "§r");
                }
                pack::ItemTooltip const collapsed{rebuilt.textLines(false),std::nullopt};
                pack::ItemTooltip const expanded{rebuilt.textLines(true),std::nullopt};
                pack::AttachmentTooltipVariants variants{collapsed.text(),expanded.text()};
                std::lock_guard lock(cacheMutex);
                if (enabled && generation==shooter::worldToken() && packGeneration==packs.generation()) {
                    attachment=storeAttachmentTooltipLocked(generation,packGeneration,showId,decodedId,std::move(variants),std::move(rebuilt));
                }
            }
        }
    }
    tooltipTrace(attachment ? "matched" : "native",
        owner.mName.get()+":contentBytes="+std::to_string(mContent->size())+":formattedBytes="+std::to_string(mFormattedContent->size()),
        shift,reinterpret_cast<uintptr_t>(&owner));
    auto renderNative=[&](std::optional<TooltipStyleTicket> const& style) {
        if (!style) { origin(context,client,owner,pass); return; }
        TooltipStyleFontSample fontSample;
        {
            TooltipStyleFontScope capture(&fontSample);
            origin(context,client,owner,pass);
        }
        logNativeTooltipStyle(*style,*this,owner,client,pass,fontSample);
    };
    if (attachment) {
        float alpha=owner.mAlpha;
        if (!std::isfinite(alpha) || alpha<=0) return;
        auto const& value=attachment->variants.select(shift);
        auto const& rich=attachment->attachment;
        if (nativeAttachmentTooltip && !(shift && rich.supportBanner)) {
            // Render cannot reliably rebuild layout after changing mContent.
            // Only paint a native box the engine has prepared for this text.
            bool changed=mContent.get()!=value;
            auto const box=mBoxDimensions.get();
            bool ready=!mFormattedContent->empty() && std::isfinite(box.x) && std::isfinite(box.y) && box.x>0 && box.y>0;
            tooltipTrace("native-box",owner.mName.get()+":changed="+std::to_string(changed)+":ready="+std::to_string(ready)
                +":formattedBytes="+std::to_string(mFormattedContent->size())+":box="+std::to_string(box.x)+"x"+std::to_string(box.y),
                shift,reinterpret_cast<uintptr_t>(&owner));
            if (!changed && ready) {
                tooltipImages.clear();
                renderNative(tooltipStyleTicket(TooltipStyleKind::NativeAttachment,shift));
                return;
            }
            if (changed && nativeAttachmentTooltip.exchange(false))
                logger().warn("[item-tooltip] native layout does not match the selected attachment text; falling back to self-drawn attachment tooltip");
        }
        auto repo=client.getMinecraftGame_DEPRECATED().getFontRepository();
        auto font=bitmapFont(*repo);
        if (font) {
            auto const& viewport=client.getGuiData()->mScreenSizeData->clientUIScreenSize.get();
            auto const cursor=mCursorPosition.get();
            std::vector<std::string> extraAttachmentLines;
            auto matchedExtra = pack::matchTooltipPrefix(mContent.get(), value);
            if (!matchedExtra) {
                matchedExtra = pack::matchTooltipPrefix(mContent.get(), attachment->variants.select(!shift));
            }
            if (matchedExtra) {
                extraAttachmentLines = std::move(*matchedExtra);
            }
            if (shift && rich.supportBanner) {
                std::vector<pack::SupportedGunIcon> cachedGuns;
                bool useCachedGuns=false;
                if (rich.supportedGuns.empty()) {
                    auto targetId=attachment->id;
                    if (targetId.ns.empty() || targetId.path.empty()) {
                        if (auto decoded=pack::decodeTooltipIdentityMarker(mContent.get())) targetId=*decoded;
                    }
                    if (!targetId.ns.empty() && !targetId.path.empty()) {
                        bool cacheHit=false;
                        {
                            std::lock_guard lock(cacheMutex);
                            if (tooltipWorld==generation && tooltipPackGeneration==packGeneration) {
                                if (auto it=supportedGunIconsCache.find(targetId);it!=supportedGunIconsCache.end()) {
                                    cachedGuns=it->second;
                                    cacheHit=true;
                                }
                            }
                        }
                        if (!cacheHit) {
                            cachedGuns=pack::buildSupportedGunIcons(packs,targetId);
                            std::lock_guard lock(cacheMutex);
                            if (enabled && generation==shooter::worldToken() && packGeneration==packs.generation()) {
                                if (tooltipWorld!=generation || tooltipPackGeneration!=packGeneration) {
                                    clearTooltipCaches();
                                    tooltipWorld=generation;
                                    tooltipPackGeneration=packGeneration;
                                }
                                supportedGunIconsCache.insert_or_assign(targetId,cachedGuns);
                            }
                        }
                        useCachedGuns=true;
                    }
                }
                if (useCachedGuns || !extraAttachmentLines.empty()) {
                    pack::AttachmentRichTooltip richWithGuns=rich;
                    if (useCachedGuns) richWithGuns.supportedGuns=std::move(cachedGuns);
                    if (!extraAttachmentLines.empty()) {
                        richWithGuns.lowerLines.insert(richWithGuns.lowerLines.end(),
                            std::make_move_iterator(extraAttachmentLines.begin()),
                            std::make_move_iterator(extraAttachmentLines.end()));
                    }
                    if (drawAttachmentTooltip(context,*font,richWithGuns,cursor.x,cursor.y,viewport.x,viewport.y,alpha,owner.mName.get(),shift,
                            TooltipSurface::Inventory,layer)) return;
                } else {
                    if (drawAttachmentTooltip(context,*font,rich,cursor.x,cursor.y,viewport.x,viewport.y,alpha,owner.mName.get(),shift,
                            TooltipSurface::Inventory,layer)) return;
                }
            } else {
                if (!extraAttachmentLines.empty()) {
                    pack::AttachmentRichTooltip richWithExtra=rich;
                    richWithExtra.lowerLines.insert(richWithExtra.lowerLines.end(),
                        std::make_move_iterator(extraAttachmentLines.begin()),
                        std::make_move_iterator(extraAttachmentLines.end()));
                    if (drawAttachmentTooltip(context,*font,richWithExtra,cursor.x,cursor.y,viewport.x,viewport.y,alpha,owner.mName.get(),false,
                            TooltipSurface::Inventory,layer)) return;
                } else {
                    if (drawAttachmentTooltip(context,*font,rich,cursor.x,cursor.y,viewport.x,viewport.y,alpha,owner.mName.get(),false,
                            TooltipSurface::Inventory,layer)) return;
                }
                auto lines=pack::tooltipLines(value);
                if (drawTooltip(context,*font,lines,cursor.x,cursor.y,viewport.x,viewport.y,alpha,owner.mName.get(),shift,
                        TooltipSurface::Inventory,layer)) return;
            }
        }
    }
    if (!attachment) {
        std::optional<pack::RichTooltip> cachedRich;
        {
            std::lock_guard lock(cacheMutex);
            if (tooltipWorld == generation && tooltipPackGeneration == packGeneration) {
                if (auto it = richTooltips.find(mContent.get()); it != richTooltips.end()) {
                    it->second.lastUsed = ++richTooltipUse;
                    cachedRich = it->second.rich;
                } else {
                    size_t bestLen = 0;
                    auto bestIt = richTooltips.end();
                    std::vector<std::string> extraLines;
                    for (auto pit = richTooltips.begin(); pit != richTooltips.end(); ++pit) {
                        if (pit->first.size() <= bestLen) continue;
                        if (auto extra = pack::matchTooltipPrefix(mContent.get(), pit->first)) {
                            bestLen = pit->first.size();
                            bestIt = pit;
                            extraLines = std::move(*extra);
                        }
                    }
                    if (bestIt != richTooltips.end()) {
                        bestIt->second.lastUsed = ++richTooltipUse;
                        cachedRich = bestIt->second.rich;
                        if (!extraLines.empty()) {
                            for (size_t i = 0; i < extraLines.size(); ++i) {
                                cachedRich->lines.push_back(pack::TooltipLine{std::move(extraLines[i]), i == 0 ? 4.f : 0.f, 0.f});
                            }
                        }
                    } else if (richTooltipMissLogs < 5 && mContent.get().find(pack::AmmoIconMarker) != std::string::npos) {
                        ++richTooltipMissLogs;
                        auto escapeSample = [](std::string_view sv) {
                            std::string out;
                            for (unsigned char ch : sv) {
                                if (ch == '\n') out += "\\n";
                                else if (ch == '\r') out += "\\r";
                                else if (ch < 0x20) out += fmt::format("\\x{:02X}", ch);
                                else out += static_cast<char>(ch);
                            }
                            return out;
                        };
                        std::string_view const sv = mContent.get();
                        std::string_view const head = sv.substr(0, std::min<size_t>(sv.size(), 80));
                        std::string_view const tail = sv.size() > 80 ? sv.substr(sv.size() - 80) : std::string_view{};
                        logger().info(
                            "[item-tooltip] rich cache miss screen={} bytes={} cacheSize={} head={:?} tail={:?}",
                            client.getScreenName(),
                            sv.size(),
                            richTooltips.size(),
                            escapeSample(head),
                            escapeSample(tail)
                        );
                    }
                }
            }
        }
        if (cachedRich && !cachedRich->empty()) {
            float const alpha = owner.mAlpha;
            if (!std::isfinite(alpha) || alpha <= 0.f) return;
            auto repo = client.getMinecraftGame_DEPRECATED().getFontRepository();
            auto font = bitmapFont(*repo);
            if (font) {
                auto const& viewport = client.getGuiData()->mScreenSizeData->clientUIScreenSize.get();
                auto const cursor = mCursorPosition.get();
                if (drawRichTooltip(context, *font, *cachedRich, cursor.x, cursor.y, viewport.x, viewport.y, alpha,
                        owner.mName.get(), TooltipSurface::Inventory, layer)) {
                    return;
                }
            }
        }
    }
    tooltipImages.clear();
    struct Scope { Scope(){tooltipRendering=true;} ~Scope(){tooltipRendering=false;} } scope;
    std::optional<TooltipStyleTicket> style;
    if (tooltipStyleActive() && !mContent->empty())
        style=tooltipStyleTicket(attachment ? TooltipStyleKind::NativeAttachment : TooltipStyleKind::Other,shift,mContent.get());
    renderNative(style);
    if (tooltipImages.empty()) return;
    auto icons=std::move(tooltipImages); tooltipImages.clear();
    context.flushText(0,std::nullopt);
    std::lock_guard lock(cacheMutex);
    if (bindImages(context)) {
        for (auto const& icon:icons) {
            if (image(context,icon.path,{icon.x,icon.y},{16,16})) {
                if (iconDiagnostics.insert("tooltip:"+client.getScreenName()).second)
                    logger().info("[item-icons] tooltip painted screen={} path={}",client.getScreenName(),icon.path);
            }
        }
    }
}
bool slotHook=false,slotUpdateHook=false,batchHook=false,tooltipFontHook=false,tooltipPaintHook=false,passesHook=false,flyingHook=false,cloneHook=false;
void draw(MinecraftUIRenderContext& context) {
    auto generation=shooter::worldToken(); if (!generation) return;
    IClientInstance& client=context.mClient;
    if (!shooter::ownsClient(&client)) return;
    auto player=client.getLocalPlayer(); if (!player || !player->isAlive() || player->isSpectator()) return;
    if (!client.getScreenName().starts_with("hud_screen")) return;
    std::lock_guard lock(cacheMutex);
    if (!bindImages(context)) return;
    auto now=nowMs();
    std::vector<Hit> hits;
    { std::lock_guard queueLock(queueMutex); hits.swap(pending); }
    for (auto const& hit:hits) if (hit.world==world && now-hit.at<=500) {
        marker.mark(hit.at,hit.kill,hit.head);
    }
    if (client.getOptions().getHideHud()) return;
    auto const& packs=TaczMod::getInstance().gunPacks();
    auto const& screen=client.getGuiData()->mScreenSizeData->clientUIScreenSize.get();
    float width=screen.x,height=screen.y;
    if (!std::isfinite(width) || !std::isfinite(height) || width<130 || height<60) return;
    auto repo=client.getMinecraftGame_DEPRECATED().getFontRepository();
    auto bitmap=bitmapFont(*repo);
    if (!bitmap) return; // repository not yet ready; no dangling/cached font reference
    auto& font=*bitmap;
    float fontUnit=model::hud::bitmapScale(static_cast<float>(context.getLineLength(font,"0",1,false)));
    bool const deferHud = scopelens::hasStagedFrame();
    std::vector<scopelens::DrawSlot> postHudSlots;
    struct PostHudFlusher {
        std::vector<scopelens::DrawSlot>& slots;
        ~PostHudFlusher() {
            if (!slots.empty()) scopelens::appendPostHudSlots(std::move(slots));
        }
    } const postHudFlusher{postHudSlots};

    auto pushHudSlotQuad = [&](
        uint64_t                                          texKey,
        uint32_t                                          texW,
        uint32_t                                          texH,
        std::shared_ptr<std::vector<uint8_t> const> const& rgba,
        glm::vec2                                         pos,
        glm::vec2                                         size,
        glm::vec2                                         uv,
        glm::vec2                                         span,
        mce::Color const&                                 col,
        float                                             alpha
    ) {
        if (!rgba || texKey == 0 || alpha <= 0.f) return;
        scopelens::DrawSlot ds;
        ds.mode        = scopelens::DrawMode::ReticleAlpha;
        ds.texFormat   = scopelens::TexFormat::Rgba8;
        ds.textureKey  = texKey;
        ds.texWidth    = texW;
        ds.texHeight   = texH;
        ds.rgba        = rgba;
        ds.tint[0]     = col.r;
        ds.tint[1]     = col.g;
        ds.tint[2]     = col.b;
        ds.alphaMul    = alpha;
        ds.alphaCutoff = 0.004f;
        ds.stencilRef  = 0;
        model::scope::packHudQuadClipTriangles(
            pos.x, pos.y, size.x, size.y, uv.x, uv.y, span.x, span.y, width, height, ds.verts
        );
        if (!ds.verts.empty()) postHudSlots.push_back(std::move(ds));
    };

    auto deferOrDrawImage = [&](
        std::string const& path,
        glm::vec2          pos,
        glm::vec2          size,
        mce::Color         color = White,
        float              alpha = 1.f,
        glm::vec2          uv    = {0, 0},
        glm::vec2          span  = {1, 1}
    ) {
        if (deferHud) {
            if (auto const* tex = texture(*context.mTextureGroup, path); tex && tex->d3dRgba && tex->d3dTexKey != 0) {
                pushHudSlotQuad(
                    tex->d3dTexKey, tex->d3dWidth, tex->d3dHeight, tex->d3dRgba, pos, size, uv, span, color, alpha
                );
                return;
            }
        }
        image(context, path, pos, size, color, alpha, uv, span);
    };

    auto deferOrDrawCenteredText = [&](
        Font&       drawFont,
        std::string line,
        float       centerX,
        float       y,
        float       scale,
        mce::Color  col,
        float       alpha,
        bool        shadow,
        bool        isUnicode
    ) {
        if (line.empty() || alpha <= 0.f) return;
        if (deferHud) {
            std::string const plain = stripMcColorCodes(line);
            if (plain.empty()) return;
            float const off = (isUnicode ? 0.5f : 1.0f) * scale;
            if (!isUnicode && isPrintableAsciiOnly(plain)) {
                auto const& atlas = ensureHudD3DFontAtlas();
                float const textW = model::textshow::measureTextWidth(plain) * scale;
                float const x0    = centerX - textW * 0.5f;
                auto pushAsciiPass = [&](float dx, float dy, mce::Color const& passCol) {
                    scopelens::DrawSlot ds;
                    ds.mode        = scopelens::DrawMode::ReticleAlpha;
                    ds.texFormat   = scopelens::TexFormat::Rgba8;
                    ds.textureKey  = 0x485544FF00000002ULL;
                    ds.texWidth    = static_cast<uint32_t>(model::textshow::FontAtlasWidth);
                    ds.texHeight   = static_cast<uint32_t>(model::textshow::FontAtlasHeight);
                    ds.rgba        = atlas;
                    ds.tint[0]     = passCol.r;
                    ds.tint[1]     = passCol.g;
                    ds.tint[2]     = passCol.b;
                    ds.alphaMul    = alpha;
                    ds.alphaCutoff = 0.05f;
                    ds.stencilRef  = 0;
                    model::scope::packHudAsciiTextClipTriangles(plain, x0 + dx, y + dy, scale, width, height, ds.verts);
                    if (!ds.verts.empty()) postHudSlots.push_back(std::move(ds));
                };
                if (shadow) pushAsciiPass(off, off, mce::Color{col.r * 0.25f, col.g * 0.25f, col.b * 0.25f, alpha});
                pushAsciiPass(0.f, 0.f, col);
                return;
            }
            std::vector<uint32_t> cps;
            model::scope::decodeUtf8Codepoints(plain, cps);
            if (!cps.empty()) {
                bool                           allPagesReady = true;
                std::vector<UnicodeGlyphPage const*> glyphPages(cps.size(), nullptr);
                float                          textW = 0.0f;
                for (size_t ci = 0; ci < cps.size(); ++ci) {
                    uint32_t const cp = cps[ci];
                    if (cp == ' ' || cp == 0x3000u) {
                        float sx = 0.f, iw = 0.f, dw = 0.f, adv = 0.f;
                        model::scope::computeUnicodeGlyphMetrics({}, 16u, cp, sx, iw, dw, adv);
                        textW += adv * scale;
                        continue;
                    }
                    if (cp > 0xFFFFu) {
                        allPagesReady = false;
                        break;
                    }
                    UnicodeGlyphPage const* pg = getOrLoadUnicodeGlyphPage(drawFont, context, (cp >> 8) & 0xFFu);
                    if (!pg) {
                        allPagesReady = false;
                        break;
                    }
                    glyphPages[ci] = pg;
                    float sx = 0.f, iw = 0.f, dw = 0.f, adv = 0.f;
                    model::scope::computeUnicodeGlyphMetrics(pg->bounds[cp & 0xFFu], pg->cellW, cp, sx, iw, dw, adv);
                    textW += adv * scale;
                }
                if (allPagesReady) {
                    float const x0     = centerX - textW * 0.5f;
                    float const glyphH = 8.0f * scale;
                    auto pushUnicodePass = [&](float dx, float dy, mce::Color const& passCol) {
                        struct PageBatch {
                            UnicodeGlyphPage const*                   page = nullptr;
                            std::vector<model::scope::ScopeLensClipVertex> verts;
                        };
                        std::vector<PageBatch> batches;
                        auto batchFor = [&](UnicodeGlyphPage const* pg) -> std::vector<model::scope::ScopeLensClipVertex>& {
                            for (auto& b : batches) {
                                if (b.page == pg) return b.verts;
                            }
                            batches.push_back(PageBatch{pg, {}});
                            return batches.back().verts;
                        };
                        float cursor = x0 + dx;
                        for (size_t ci = 0; ci < cps.size(); ++ci) {
                            uint32_t const          cp = cps[ci];
                            UnicodeGlyphPage const* pg = glyphPages[ci];
                            float sx = 0.f, iw = 0.f, dw = 0.f, adv = 0.f;
                            model::scope::computeUnicodeGlyphMetrics(
                                pg ? pg->bounds[cp & 0xFFu] : model::scope::UnicodeGlyphBounds{},
                                pg ? pg->cellW : 16u,
                                cp,
                                sx,
                                iw,
                                dw,
                                adv
                            );
                            if (pg && dw > 0.0f && iw > 0.0f) {
                                uint32_t const idx = cp & 0xFFu;
                                uint32_t const col = idx & 15u;
                                uint32_t const row = (idx >> 4) & 15u;
                                float const    u0  = (static_cast<float>(col * pg->cellW) + sx) / static_cast<float>(pg->width);
                                float const    v0  = static_cast<float>(row * pg->cellH) / static_cast<float>(pg->height);
                                float const    du  = iw / static_cast<float>(pg->width);
                                float const    dv  = static_cast<float>(pg->cellH) / static_cast<float>(pg->height);
                                model::scope::packHudQuadClipTriangles(
                                    cursor, y + dy, dw * scale, glyphH, u0, v0, du, dv, width, height, batchFor(pg)
                                );
                            }
                            cursor += adv * scale;
                        }
                        for (auto& b : batches) {
                            if (b.verts.empty() || !b.page) continue;
                            scopelens::DrawSlot ds;
                            ds.mode        = scopelens::DrawMode::ReticleAlpha;
                            ds.texFormat   = scopelens::TexFormat::Rgba8;
                            ds.textureKey  = b.page->texKey;
                            ds.texWidth    = b.page->width;
                            ds.texHeight   = b.page->height;
                            ds.rgba        = b.page->rgba;
                            ds.tint[0]     = passCol.r;
                            ds.tint[1]     = passCol.g;
                            ds.tint[2]     = passCol.b;
                            ds.alphaMul    = alpha;
                            ds.alphaCutoff = 0.05f;
                            ds.stencilRef  = 0;
                            ds.verts       = std::move(b.verts);
                            postHudSlots.push_back(std::move(ds));
                        }
                    };
                    if (shadow) {
                        pushUnicodePass(off, off, mce::Color{col.r * 0.25f, col.g * 0.25f, col.b * 0.25f, alpha});
                    }
                    pushUnicodePass(0.f, 0.f, col);
                    return;
                }
            }
            float const guiScale = std::max(1.0f, static_cast<float>(client.getGuiData()->mGuiScale));
            int const   pxH      = std::clamp(static_cast<int>(std::lround(10.0f * scale * guiScale)), 10, 96);
            if (GdiTextTex const* gdi = getOrRasterizeGdiText(plain, pxH)) {
                float const gw = static_cast<float>(gdi->width) / guiScale;
                float const gh = static_cast<float>(gdi->height) / guiScale;
                float const x0 = centerX - gw * 0.5f;
                if (shadow) {
                    pushHudSlotQuad(
                        gdi->key, gdi->width, gdi->height, gdi->rgba,
                        {x0 + off, y + off}, {gw, gh}, {0.f, 0.f}, {1.f, 1.f},
                        mce::Color{col.r * 0.25f, col.g * 0.25f, col.b * 0.25f, alpha}, alpha
                    );
                }
                pushHudSlotQuad(
                    gdi->key, gdi->width, gdi->height, gdi->rgba,
                    {x0, y}, {gw, gh}, {0.f, 0.f}, {1.f, 1.f}, col, alpha
                );
                return;
            }
        }
        float const lineW = static_cast<float>(context.getLineLength(drawFont, line, scale, false));
        float const x     = centerX - lineW * 0.5f;
        if (shadow) {
            mce::Color c = col;
            c.a          = alpha;
            textManualShadow(context, drawFont, std::move(line), {x, y}, scale, c, isUnicode);
        } else {
            TextMeasureData const  measure{scale, 0, false, false, false, ui::TextAlignment::Left};
            CaretMeasureData const caret{-1, false};
            context.drawText(
                drawFont,
                RectangleArea{x, x + lineW + 8.f, y, y + 16.f * scale},
                std::move(line),
                col,
                alpha,
                ui::TextAlignment::Left,
                measure,
                caret
            );
        }
        context.flushText(0, std::nullopt);
    };

    auto drawCentered = [&](std::string line, float y, mce::Color const& col) {
        deferOrDrawCenteredText(font, std::move(line), width * 0.5f, y, fontUnit, col, 1.f, false, false);
    };
    {
        DisplayCaseHintState hint{};
        {
            std::lock_guard hintLock(displayCaseHintMutex);
            if (displayCaseHint.active) {
                if (now < displayCaseHint.showUntilMs) {
                    hint = displayCaseHint;
                } else {
                    displayCaseHint.active = false;
                }
            }
        }
        if (hint.active) {
            auto const locale  = getI18n().getCurrentLanguage()->getFullLanguageCode();
            char const* key    = hint.locked ? "gui.tacz.display_case.locked_hint" : "gui.tacz.display_case.unlocked_hint";
            std::string pattern = packs.localize(key, locale);
            if (pattern.empty() || pattern == key) {
                pattern = hint.locked ? "It's locked. [%s] to unlock." : "It's unlocked. [%s] to lock.";
            }
            std::string const keyCombo = formatDisplayCaseKeyCombo(client, locale);
            drawCentered(gun::interact::formatInteractPrompt(pattern, keyCombo), height * 0.5f + 32.f, rgb(0xFFFF55));
            context.flushText(0, std::nullopt);
        }
    }
    {
        HudToastState toast{};
        {
            std::lock_guard toastLock(toastMutex);
            if (hudToast.active) {
                if (now < hudToast.untilMs) {
                    toast = hudToast;
                } else {
                    hudToast.active = false;
                }
            }
        }
        if (toast.active && !toast.text.empty()) {
            int64_t const remainingMs = toast.untilMs - now;
            int64_t const fadeWindow  = std::min<int64_t>(500, toast.durationMs);
            float const   alpha       = fadeWindow > 0 && remainingMs < fadeWindow
                                            ? std::clamp(static_cast<float>(remainingMs) / static_cast<float>(fadeWindow), 0.f, 1.f)
                                            : 1.f;
            if (alpha > 0.f) {
                auto        uFontPtr   = unicodeFont(*repo);
                Font&       toastFont  = uFontPtr ? *uFontPtr : font;
                float const toastScale = uFontPtr ? 1.f : fontUnit;
                deferOrDrawCenteredText(
                    toastFont,
                    std::move(toast.text),
                    width * 0.5f,
                    height - 62.f,
                    toastScale,
                    rgb(toast.colorRgb),
                    alpha,
                    true,
                    static_cast<bool>(uFontPtr)
                );
            }
        }
    }
    auto gun=nbt::readGun(player->getSelectedItem()); if (!gun) return;
    if (killAmountEnable.load(std::memory_order_relaxed)) {
        model::killamount::KillAmountSample killSample;
        {
            std::lock_guard kLock(killAmountMutex);
            if (killAmountWorld == world) {
                killSample = killAmount.sample(now, killAmountTimeoutMs.load(std::memory_order_relaxed));
            }
        }
        if (killSample.visible && !killSample.text.empty()) {
            auto        uFontPtr = unicodeFont(*repo);
            Font&       kFont    = uFontPtr ? *uFontPtr : font;
            float const kScale   = uFontPtr ? 0.5f : (0.5f * fontUnit);
            deferOrDrawCenteredText(
                kFont,
                std::move(killSample.text),
                width * 0.5f,
                height - 45.5f,
                kScale,
                rgb(killSample.rgb24),
                killSample.alpha,
                true,
                static_cast<bool>(uFontPtr)
            );
        }
    }
    auto entry=packs.gun(gun->gunId);
    auto display=entry && entry->index.display ? packs.gunDisplay(*entry->index.display) : nullptr;
    if (!entry || !display) return;
    auto const& data=entry->data;
    if (gunHudEnableAtomic.load(std::memory_order_relaxed)) {
        bool dummy=gun->dummyAmmo.has_value();
        auto ammoKey=gun->gunId.toString()+":"+std::to_string(player->getSelectedItemSlot())+":"
            +std::to_string(gun->dummyAmmo.value_or(-1))+":"+std::to_string(player->isCreative());
        if (ammoGun!=ammoKey || countAt<0 || now-countAt>=50) {
            ammoGun=ammoKey; countAt=now;
            reserve=gun::reserveAmmoCount(!player->isCreative(),gun->dummyAmmo,
                !dummy && data.ammoId ? nbt::countAmmo(*player,*data.ammoId) : 0);
        }
        bool inventory=data.reload.type==pack::FeedType::Inventory;
        auto heat=shooter::syncedHeat(gun->gunId,player->getSelectedItemSlot(),gun->heat.value_or(gun::HeatState{}));
        bool overheated=data.heat && heat.locked;
        int amount=model::hud::currentAmmo(inventory ? reserve : gun->ammo,gun->barrel,data.bolt);
        auto capacity=nbt::maxAmmoCount(*gun,data);
        auto current=model::hud::ammoText(amount,capacity,display->ammoPercent);
        auto spare=model::hud::reserveText(reserve,player->isCreative(),data.reload.infinite,inventory);
        float currentWidth=static_cast<float>(context.getLineLength(font,current,fontUnit,false));
        auto hud=model::hud::layout(width,height,currentWidth);
        context.fillRectangle(RectangleArea{hud.line.x,hud.line.z,hud.line.y,hud.line.w},White,1);
        context.flushImages(White,1,HashedString{"ui_fillColor"});
        text(context,font,current,hud.current,fontUnit*model::hud::Layout::CurrentScale,rgb(model::hud::currentColor(amount,capacity,inventory,dummy,overheated)));
        text(context,font,spare,hud.reserve,fontUnit*model::hud::Layout::ReserveScale,rgb(model::hud::reserveColor(inventory,dummy)));
        auto gameVersion=std::to_string(SharedConstants::MajorVersion())+"."+std::to_string(SharedConstants::MinorVersion())
            +"."+std::to_string(SharedConstants::PatchVersion());
        auto version=model::hud::versionText(gameVersion,TACZ_VERSION);
        text(context,font,version,hud.version,fontUnit*model::hud::Layout::VersionScale,Gray,true);
        context.flushText(0,std::nullopt);
        auto icon=(amount<=0 || overheated) && display->hudEmpty ? display->hudEmpty : display->hud;
        if (icon) image(context,pack::assetPath(*icon,"textures",".png"),hud.gunIcon,model::hud::Layout::GunSize,(amount<=0 || overheated) && !display->hudEmpty ? mce::Color{1.f,.3f,.3f,1.f} : White);
        auto mode=gun->fireMode==pack::FireMode::Auto ? "auto" : gun->fireMode==pack::FireMode::Burst ? "burst" : "semi";
        image(context,std::string("assets/tacz/textures/hud/fire_mode_")+mode+".png",hud.fireMode,model::hud::Layout::ModeSize);
        if (data.heat) {
            float progress=gun::heatProgress(*data.heat,heat.amount);
            float scale=heatScale=model::heatHud::scale(heatScale,progress);
            int const tick=static_cast<int>((now/50)%20);
            auto tint=rgb(model::heatHud::color(progress,overheated,tick));
            auto frameTint=rgb(model::heatHud::frameColor(overheated,tick));
            auto label=model::heatHud::label(progress,overheated);
            auto const [x,y]=model::heatHud::centerPos(width,height,scale);
            float const barX = x - 30 * scale;
            float const barW = static_cast<float>(static_cast<int>(progress * 60)) * scale;
            if (deferHud && barW > 0.f) {
                pushHudSlotQuad(
                    0x485544FF00000001ULL, 1, 1, ensureHudD3DWhite(),
                    {barX, y + 30 * scale}, {barW, 4 * scale}, {0.f, 0.f}, {1.f, 1.f}, tint, .62f
                );
            } else {
                context.fillRectangle(RectangleArea{barX, barX + barW, y + 30 * scale, y + 34 * scale}, tint, .62f);
                context.flushImages(White, 1, HashedString{"ui_fillColor"});
            }
            deferOrDrawImage("assets/tacz/textures/hud/heat_base.png",{x-64*scale,y-44*scale},{128*scale,128*scale},frameTint);
            auto uFontPtr=unicodeFont(*repo);
            Font& labelFont=uFontPtr ? *uFontPtr : font;
            float labelScale=uFontPtr ? scale : fontUnit*scale;
            deferOrDrawCenteredText(
                labelFont, std::move(label), x, y + 38 * scale, labelScale,
                overheated ? tint : White, 1.f, true, static_cast<bool>(uFontPtr)
            );
        }
        auto hudRevision=debug::hudRevision.load();
        if (loggedHudRevision!=hudRevision) {
            loggedHudRevision=hudRevision;
            auto sources=font.getFontSources();
            logger().info("[hud-layout] world={} gun={} magazine={} rawChamber={} bolt={} effective={} text={} reserve={} percent={} GUI={}x{} guiScale={} bitmap={} digitAdvance={} fontUnit={} wrapHeight={} nativeScale={} version={}",
                world,gun->gunId.toString(),gun->ammo,gun->barrel,data.bolt ? static_cast<int>(*data.bolt) : -1,amount,current,spare,display->ammoPercent,
                width,height,client.getGuiData()->mGuiScale,static_cast<std::string const&>(sources.first),
                context.getLineLength(font,"0",1,false),fontUnit,font.getWrapHeight(),font.getScaleFactor(),version);
        }
    }
    auto animation=anim::hudState(); auto aiming=aim::snapshot();
    bool same=animation.world==world && animation.gun==gun->gunId && animation.client==clientOwner;
    model::hud::CrosshairState cross;
    cross.holding=true; cross.firstPerson=client.getOptions().getPlayerViewPerspective()==0;
    cross.reloading=gun::isReloading(shooter::reloadState()); cross.animationHide=same && animation.hideCrosshair;
    cross.puttingAway=animation.puttingAway; cross.forceInAds=display->showCrosshair;
    cross.aim=aiming.world==world && aiming.gun==gun->gunId ? aiming.progress : 0;
    if (model::hud::crosshairVisible(cross)) deferOrDrawImage("assets/tacz/textures/crosshair/normal/"+crosshair+".png",{width/2-8,height/2-8},{16,16},White,.9f);
    auto hit=marker.sample(now, hitMarkerStartPosAtomic.load(std::memory_order_relaxed));
    if (hit.alpha>0) {
        auto color=hit.red ? mce::Color{1.f,0.f,0.f,1.f} : White;
        Texture const* hitTex = deferHud ? texture(*context.mTextureGroup, "assets/tacz/textures/crosshair/hit/hit_marker.png") : nullptr;
        if (deferHud && hitTex && hitTex->d3dRgba && hitTex->d3dTexKey != 0) {
            scopelens::DrawSlot ds;
            ds.mode        = scopelens::DrawMode::ReticleAlpha;
            ds.texFormat   = scopelens::TexFormat::Rgba8;
            ds.textureKey  = hitTex->d3dTexKey;
            ds.texWidth    = hitTex->d3dWidth;
            ds.texHeight   = hitTex->d3dHeight;
            ds.rgba        = hitTex->d3dRgba;
            ds.tint[0]     = color.r;
            ds.tint[1]     = color.g;
            ds.tint[2]     = color.b;
            ds.alphaMul    = hit.alpha;
            ds.alphaCutoff = 0.004f;
            ds.stencilRef  = 0;
            for (int q = 0; q < 4; ++q) {
                float u = q % 2 ? .5f : 0, v = q / 2 ? .5f : 0;
                float x = width / 2 - 8 + (q % 2 ? 8 + hit.offset : -hit.offset);
                float y = height / 2 - 8 + (q / 2 ? 8 + hit.offset : -hit.offset);
                model::scope::packHudQuadClipTriangles(x, y, 8.f, 8.f, u, v, .5f, .5f, width, height, ds.verts);
            }
            if (!ds.verts.empty()) postHudSlots.push_back(std::move(ds));
        } else {
            for (int q=0;q<4;++q) {
                float u=q%2 ? .5f : 0,v=q/2 ? .5f : 0;
                float x=width/2-8+(q%2 ? 8+hit.offset : -hit.offset);
                float y=height/2-8+(q/2 ? 8+hit.offset : -hit.offset);
                image(context,"assets/tacz/textures/crosshair/hit/hit_marker.png",{x,y},{8,8},color,hit.alpha,{u,v},{.5f,.5f});
            }
        }
    }
    auto const interactCfg = shooter::interactConfig();
    if (!disableInteractHudTextAtomic.load(std::memory_order_relaxed) && !interactCfg.disableHudText && interactCfg.enabled) {
        auto const target = shooter::currentInteractTarget();
        if (target.valid) {
            auto const locale = getI18n().getCurrentLanguage()->getFullLanguageCode();
            std::string pattern = packs.localize("gui.tacz.interact_key.text.desc", locale);
            if (pattern.empty() || pattern == "gui.tacz.interact_key.text.desc") {
                pattern = "[%s] to interact";
            }
            std::string title = gun::interact::formatInteractPrompt(pattern, interactCfg.keyText());
            // Java ChatFormatting.YELLOW (0xFFFF55) at y = height/2 - 25, ChatFormatting.GRAY (0xAAAAAA) at -14.
            drawCentered(std::move(title), height * 0.5f - 25.f, rgb(0xFFFF55));
            if (target.isWorkbench || target.kind == gun::interact::InteractTargetKind::Workbench) {
                std::string subtitle = packs.localize("gui.tacz.interact_key.text.gun_smith_table_filter", locale);
                if (!subtitle.empty() && subtitle != "gui.tacz.interact_key.text.gun_smith_table_filter") {
                    drawCentered(std::move(subtitle), height * 0.5f - 14.f, rgb(0xAAAAAA));
                }
            } else if (target.kind == gun::interact::InteractTargetKind::AmmoStorage) {
                std::string subtitle = packs.localize("gui.tacz.interact_key.text.ammo_storage_pickup", locale);
                if (!subtitle.empty() && subtitle != "gui.tacz.interact_key.text.ammo_storage_pickup") {
                    drawCentered(std::move(subtitle), height * 0.5f - 14.f, rgb(0xAAAAAA));
                }
            }
            context.flushText(0, std::nullopt);
        }
    }
}
bool drawTooltipContent(MinecraftUIRenderContext& context,Font& bitmapFont,std::span<std::string const> lines,
    float cursorX,float cursorY,float viewportW,float viewportH,float alpha,std::string_view id,bool shift,
    TooltipSurface surface,NinePatchLayer const* layer,pack::AttachmentRichTooltip const* expanded,
    std::span<std::string const> ammoIcons={}) {
    if (lines.empty() || !std::isfinite(alpha) || alpha<=0) return false;

    auto widthOf=[&](std::string const& line) { return float(context.getLineLength(bitmapFont,line,1,false)); };
    float width=1.f;
    for (auto const& line:lines) width=std::max(width,widthOf(line));
    float const lineHeight=bitmapFont.getWrapHeight();
    if (!std::isfinite(lineHeight) || lineHeight<=0) return false;
    tip::AttachmentGridLayout grid{};
    tip::BoxLayout box;
    if (expanded) {
        for (auto const& line:expanded->lowerLines) width=std::max(width,widthOf(line));
        width=std::max(width,widthOf(*expanded->supportBanner)+2.f*tip::SupportInset);
        grid=tip::computeAttachmentGridLayout(width,lineHeight,lines.size(),expanded->lowerLines.size(),expanded->supportedGuns.size());
        box=tip::computeTooltipLayout(cursorX,cursorY,grid.contentWidth,grid.contentHeight,viewportW,viewportH);
        box.lineStep=lineHeight*box.scale;
    } else {
        box=tip::computeTooltipLayout(cursorX,cursorY,width,lineHeight,lines.size(),viewportW,viewportH);
    }
    if (box.scale<=0) return false;

    auto const style=activeTooltipBackground(context);
    auto slice=style.slice;
    if (expanded) {
        slice.w*=box.scale; slice.e*=box.scale; slice.n*=box.scale; slice.s*=box.scale;
    }
    auto const quads=tip::buildNineSliceQuads(box.boxX,box.boxY,box.boxW,box.boxH,slice);
    bool textured=false;
    if (quads.count) {
        auto const* native=matchingTooltipTexture(layer,style);
        textured=native && drawTooltipTexture(context,quads,*native,alpha);
        if (!textured) {
            auto const texture=context.getTexture(ResourceLocation(Core::PathView(style.resourcePath),style.fs),false);
            textured=drawTooltipTexture(context,quads,texture,alpha);
        }
    }
    if (!textured) drawTooltipRectangle(context,box,alpha);
    if (expanded) drawSupportedGuns(context,*expanded,grid,box,alpha);

    TextMeasureData const measure{box.scale,0,false,false,false,ui::TextAlignment::Left};
    CaretMeasureData const caret{-1,false};
    float const textRight=box.textX+box.textW+(expanded ? box.scale : 1.f);
    auto drawLine=[&](std::string const& line,float x,float y,mce::Color const& color) {
        context.drawText(bitmapFont,RectangleArea{x,textRight,y,y+box.lineStep},std::string(line),
            color,alpha,ui::TextAlignment::Left,measure,caret);
    };
    auto drawLines=[&](std::span<std::string const> section,float y,bool applyTitleGap) {
        for (size_t i=0;i<section.size();++i) {
            if (applyTitleGap && i==1) y+=tip::TitleGap*box.scale;
            drawLine(section[i],box.textX,y,White);
            y+=box.lineStep;
        }
    };
    drawLines(lines,box.textY,expanded!=nullptr);
    if (expanded) {
        drawLine(*expanded->supportBanner,box.textX+tip::SupportInset*box.scale,
            box.textY+(grid.bannerY+tip::SupportInset)*box.scale,rgb(0xE3F2FD));
        drawLines(expanded->lowerLines,box.textY+grid.lowerTextY*box.scale,false);
    }
    context.flushText(0,std::nullopt);
    if (!ammoIcons.empty()) {
        try {
            std::lock_guard lock(cacheMutex);
            if (bindImages(context)) {
                float const iconSize=16.f*box.scale;
                size_t iconIdx=0;
                for (size_t i=0;i<lines.size() && iconIdx<ammoIcons.size();++i) {
                    if (lines[i].find(pack::AmmoIconMarker)==std::string::npos) continue;
                    if (!ammoIcons[iconIdx].empty()) {
                        image(context,ammoIcons[iconIdx],{box.textX,box.textY+static_cast<float>(i)*box.lineStep},{iconSize,iconSize},White,alpha);
                    }
                    ++iconIdx;
                }
            }
        } catch (std::exception const& e) {
            if (!warned.exchange(true)) logger().warn("[hud] tooltip ammo icon failed: {}",e.what());
        }
    }

    if (!id.empty()) {
        auto const kind=surface==TooltipSurface::Inventory ? TooltipStyleKind::Inventory : TooltipStyleKind::Refit;
        if (auto ticket=tooltipStyleTicket(kind,shift)) {
            auto const source=!textured ? "fallback-rect" : style.fromNativeLayer ? "native-layer" : "default-pack";
            auto const lineCount=lines.size()+(expanded ? 1+expanded->lowerLines.size() : 0);
            logSelfDrawnTooltipStyle(*ticket,context.mClient,id,{cursorX,cursorY},{viewportW,viewportH},box,
                lineHeight,alpha,lineCount,source,style.resourcePath);
        }
    }
    return true;
}
size_t utf8CodepointLength(std::string_view s, size_t pos) {
    unsigned char const c = static_cast<unsigned char>(s[pos]);
    size_t len = 1;
    if ((c & 0xE0u) == 0xC0u) len = 2;
    else if ((c & 0xF0u) == 0xE0u) len = 3;
    else if ((c & 0xF8u) == 0xF0u) len = 4;
    return std::min(len, s.size() - pos);
}

std::string activeFormatPrefix(std::string_view prefix) {
    std::string colorCode;
    bool bold = false, italic = false, underline = false, strike = false, obf = false;
    for (size_t i = 0; i < prefix.size();) {
        if (prefix.substr(i).starts_with("§") && i + std::string_view("§").size() < prefix.size()) {
            char code = prefix[i + std::string_view("§").size()];
            if (code >= 'A' && code <= 'Z') code = static_cast<char>(code + ('a' - 'A'));
            if (code == 'r') {
                colorCode.clear();
                bold = italic = underline = strike = obf = false;
            } else if (code == 'l') bold = true;
            else if (code == 'o') italic = true;
            else if (code == 'n') underline = true;
            else if (code == 'm') strike = true;
            else if (code == 'k') obf = true;
            else {
                colorCode = std::string("§") + code;
                bold = italic = underline = strike = obf = false;
            }
            i += std::string_view("§").size() + 1;
            continue;
        }
        i += utf8CodepointLength(prefix, i);
    }
    std::string out = colorCode;
    if (obf) out += "§k";
    if (bold) out += "§l";
    if (strike) out += "§m";
    if (underline) out += "§n";
    if (italic) out += "§o";
    return out;
}

void wrapRichTooltipLines(
    MinecraftUIRenderContext& context,
    Font& bitmapFont,
    pack::RichTooltip const& src,
    float maxWidth,
    pack::RichTooltip& dst,
    std::vector<float>& outWidths
) {
    dst.lines.clear();
    dst.icons.clear();
    outWidths.clear();
    std::vector<size_t> lineRemap(src.lines.size(), 0);
    auto widthOf = [&](std::string const& line) { return float(context.getLineLength(bitmapFont, line, 1, false)); };

    for (size_t idx = 0; idx < src.lines.size(); ++idx) {
        lineRemap[idx] = dst.lines.size();
        auto const& line = src.lines[idx];
        float const limit = std::max(40.f, maxWidth - line.indentX);
        float const fullW = widthOf(line.text);
        if (fullW <= limit || line.text.empty()) {
            dst.lines.push_back(line);
            outWidths.push_back(fullW);
            continue;
        }
        std::string remaining = line.text;
        bool firstChunk = true;
        while (!remaining.empty()) {
            float const remW = widthOf(remaining);
            if (remW <= limit) {
                dst.lines.push_back(pack::TooltipLine{std::move(remaining), firstChunk ? line.gapBefore : 0.f, line.indentX});
                outWidths.push_back(remW);
                break;
            }
            size_t lastFit = 0;
            size_t lastSpace = std::string::npos;
            for (size_t pos = 0; pos < remaining.size();) {
                if (remaining.substr(pos).starts_with("§") && pos + std::string_view("§").size() < remaining.size()) {
                    pos += std::string_view("§").size() + 1;
                    continue;
                }
                size_t const step = utf8CodepointLength(remaining, pos);
                size_t const nextPos = pos + step;
                std::string const prefix = remaining.substr(0, nextPos);
                if (widthOf(prefix) <= limit) {
                    lastFit = nextPos;
                    if (step == 1 && remaining[pos] == ' ') lastSpace = pos;
                } else {
                    break;
                }
                pos = nextPos;
            }
            if (lastFit == 0) {
                lastFit = std::min(remaining.size(), utf8CodepointLength(remaining, 0));
                if (remaining.substr(0).starts_with("§") && remaining.size() > std::string_view("§").size()) {
                    lastFit = std::min(remaining.size(), std::string_view("§").size() + 1);
                }
            }
            size_t const cutPos = (lastSpace != std::string::npos && lastSpace > 0) ? lastSpace : lastFit;
            std::string chunk = remaining.substr(0, cutPos);
            std::string carry = activeFormatPrefix(chunk);
            dst.lines.push_back(pack::TooltipLine{chunk, firstChunk ? line.gapBefore : 0.f, line.indentX});
            outWidths.push_back(widthOf(chunk));
            size_t resume = (lastSpace != std::string::npos && lastSpace > 0) ? (lastSpace + 1) : cutPos;
            remaining = carry + remaining.substr(resume);
            firstChunk = false;
            if (remaining == carry) break;
        }
    }
    for (auto const& icon : src.icons) {
        if (icon.anchorLine >= lineRemap.size()) continue;
        auto mapped = icon;
        mapped.anchorLine = lineRemap[icon.anchorLine];
        dst.icons.push_back(std::move(mapped));
    }
}
} // namespace

bool drawRichTooltip(MinecraftUIRenderContext& context,Font& bitmapFont,pack::RichTooltip const& rich,
    float cursorX,float cursorY,float viewportW,float viewportH,float alpha,std::string_view id,
    TooltipSurface surface,NinePatchLayer const* layer) {
    if (rich.empty() || !std::isfinite(alpha) || alpha<=0) return false;
    float const lineHeight=bitmapFont.getWrapHeight();
    if (!std::isfinite(lineHeight) || lineHeight<=0) return false;

    pack::RichTooltip wrapped;
    std::vector<float> widths;
    wrapRichTooltipLines(context, bitmapFont, rich, tip::DefaultMaxTooltipTextWidth, wrapped, widths);
    if (wrapped.empty()) return false;

    std::vector<tip::RichLineSpec> lineSpecs;
    lineSpecs.reserve(wrapped.lines.size());
    for (size_t i = 0; i < wrapped.lines.size(); ++i) {
        lineSpecs.push_back(tip::RichLineSpec{widths[i], wrapped.lines[i].gapBefore, wrapped.lines[i].indentX});
    }
    std::vector<tip::RichIconSpec> iconSpecs;
    iconSpecs.reserve(wrapped.icons.size());
    for (auto const& ic : wrapped.icons) {
        iconSpecs.push_back(tip::RichIconSpec{ic.anchorLine, ic.offsetX, ic.offsetY, ic.size});
    }
    auto const metrics = tip::computeRichTooltipMetrics(lineSpecs, iconSpecs, lineHeight);
    auto box = tip::computeTooltipLayout(cursorX, cursorY, metrics.contentWidth, metrics.contentHeight, viewportW, viewportH);
    if (box.scale <= 0) return false;
    box.lineStep = lineHeight * box.scale;

    auto const style=activeTooltipBackground(context);
    auto slice=style.slice;
    slice.w*=box.scale; slice.e*=box.scale; slice.n*=box.scale; slice.s*=box.scale;
    auto const quads=tip::buildNineSliceQuads(box.boxX,box.boxY,box.boxW,box.boxH,slice);
    bool textured=false;
    if (quads.count) {
        auto const* native=matchingTooltipTexture(layer,style);
        textured=native && drawTooltipTexture(context,quads,*native,alpha);
        if (!textured) {
            auto const texture=context.getTexture(ResourceLocation(Core::PathView(style.resourcePath),style.fs),false);
            textured=drawTooltipTexture(context,quads,texture,alpha);
        }
    }
    if (!textured) drawTooltipRectangle(context,box,alpha);

    TextMeasureData const measure{box.scale,0,false,false,false,ui::TextAlignment::Left};
    CaretMeasureData const caret{-1,false};
    float const textRight=box.textX+box.textW+box.scale;
    for (size_t i=0;i<wrapped.lines.size();++i) {
        float const x=box.textX+wrapped.lines[i].indentX*box.scale;
        float const y=box.textY+metrics.lineY[i]*box.scale;
        context.drawText(bitmapFont,RectangleArea{x,textRight,y,y+box.lineStep},std::string(wrapped.lines[i].text),
            White,alpha,ui::TextAlignment::Left,measure,caret);
    }
    context.flushText(0,std::nullopt);

    if (!wrapped.icons.empty()) {
        try {
            std::lock_guard lock(cacheMutex);
            if (bindImages(context)) {
                for (auto const& ic : wrapped.icons) {
                    if (ic.path.empty() || ic.anchorLine >= metrics.lineY.size()) continue;
                    float const ix=box.textX+ic.offsetX*box.scale;
                    float const iy=box.textY+(metrics.lineY[ic.anchorLine]+ic.offsetY)*box.scale;
                    float const sz=ic.size*box.scale;
                    image(context,ic.path,{ix,iy},{sz,sz},White,alpha);
                }
            }
        } catch (std::exception const& e) {
            if (!warned.exchange(true)) logger().warn("[hud] rich tooltip icon failed: {}",e.what());
        }
    }

    if (!id.empty()) {
        auto const kind=surface==TooltipSurface::Inventory ? TooltipStyleKind::Inventory : TooltipStyleKind::Refit;
        if (auto ticket=tooltipStyleTicket(kind,false)) {
            auto const source=!textured ? "fallback-rect" : style.fromNativeLayer ? "native-layer" : "default-pack";
            logSelfDrawnTooltipStyle(*ticket,context.mClient,id,{cursorX,cursorY},{viewportW,viewportH},box,
                lineHeight,alpha,wrapped.lines.size(),source,style.resourcePath);
        }
    }
    return true;
}

bool drawTooltip(MinecraftUIRenderContext& context,Font& bitmapFont,std::span<std::string const> lines,
    float cursorX,float cursorY,float viewportW,float viewportH,float alpha,std::string_view id,bool shift,
    TooltipSurface surface,NinePatchLayer const* layer,std::span<std::string const> ammoIcons) {
    return drawTooltipContent(context,bitmapFont,lines,cursorX,cursorY,viewportW,viewportH,alpha,id,shift,surface,layer,nullptr,ammoIcons);
}
bool drawTooltip(MinecraftUIRenderContext& context,Font& bitmapFont,std::span<std::string const> lines,
    float cursorX,float cursorY,float viewportW,float viewportH,float alpha,std::string_view id,bool shift,
    TooltipSurface surface,NinePatchLayer const* layer,std::string_view ammoIcon) {
    if (ammoIcon.empty()) {
        return drawTooltipContent(context,bitmapFont,lines,cursorX,cursorY,viewportW,viewportH,alpha,id,shift,surface,layer,nullptr,{});
    }
    std::array<std::string,1> const single{std::string(ammoIcon)};
    return drawTooltipContent(context,bitmapFont,lines,cursorX,cursorY,viewportW,viewportH,alpha,id,shift,surface,layer,nullptr,single);
}

bool drawAttachmentTooltip(MinecraftUIRenderContext& context,Font& bitmapFont,pack::AttachmentRichTooltip const& attachment,
    float cursorX,float cursorY,float viewportW,float viewportH,float alpha,std::string_view id,bool shift,
    TooltipSurface surface,NinePatchLayer const* layer) {
    if (shift && attachment.supportBanner)
        return drawTooltipContent(context,bitmapFont,attachment.upperLines,cursorX,cursorY,viewportW,viewportH,alpha,id,shift,surface,layer,&attachment);
    pack::RichTooltip rich;
    for (size_t i=0;i<attachment.upperLines.size();++i) {
        rich.lines.push_back(pack::TooltipLine{attachment.upperLines[i], i==1 ? tip::TitleGap : 0.f, 0.f});
    }
    if (!attachment.shiftHint.empty()) {
        rich.lines.push_back(pack::TooltipLine{attachment.shiftHint, tip::CollapsedShiftGap, 0.f});
    }
    for (size_t i=0;i<attachment.lowerLines.size();++i) {
        rich.lines.push_back(pack::TooltipLine{attachment.lowerLines[i], i==0 ? tip::CollapsedFooterGap : 0.f, 0.f});
    }
    return drawRichTooltip(context,bitmapFont,rich,cursorX,cursorY,viewportW,viewportH,alpha,id,surface,layer);
}

void load() {}

bool drawUiImage(MinecraftUIRenderContext& context,std::string const& path,glm::vec2 pos,glm::vec2 size,
    mce::Color color,float alpha,glm::vec2 uv,glm::vec2 span) {
    std::lock_guard lock(cacheMutex);
    try { return bindImages(context) && image(context,path,pos,size,color,alpha,uv,span); }
    catch (std::exception const& e) { if (!warned.exchange(true)) logger().warn("[hud] ui image failed: {}",e.what()); return false; }
}
void enable() {
    configure();
    if (!hudConfigListenerId) hudConfigListenerId = config::addClientListener(applyHudConfig);
    enabled=true;
    slotHook=PackSlotIcon::hook()==0;
    slotUpdateHook=PackSlotUpdate::hook()==0;
    batchHook=PackSlotBatch::hook()==0;
    passesHook=PackSlotPasses::hook()==0;
    flyingHook=PackFlyingIcon::hook()==0;
    cloneHook=PackSlotClone::hook()==0;
    tooltipFontHook=PackTooltipFont::hook()==0;
    tooltipPaintHook=PackTooltipPaint::hook()==0;
    try { tooltipUpdateHookCode=PackTooltipUpdate::hook(); }
    catch (...) { tooltipUpdateHookCode=-1; }
    tooltipUpdateHook=tooltipUpdateHookCode==0;
    auto installGuiHook=[](auto hook) {
        try { return hook(true)==0; }
        catch (...) { return false; }
    };
    guiItemHook=installGuiHook(&PackGuiItem::hook);
    guiItemChunkHook=installGuiHook(&PackGuiItemChunk::hook);
    guiBatchBeginHook=installGuiHook(&PackGuiBatchBegin::hook);
    guiBatchEndHook=installGuiHook(&PackGuiBatchEnd::hook);
    guiIconBatchReady=guiItemChunkHook && guiBatchBeginHook && guiBatchEndHook;
    logger().info("[gui-icon] renderGuiItemNew={} renderGuiItemInChunk={} beginSharedMeshBatch={} endSharedMeshBatch={}",
        guiItemHook,guiItemChunkHook,guiBatchBeginHook,guiBatchEndHook);
    logger().info("[tooltip] hooks update={} calls={} code={} observeOnly=true",tooltipUpdateHook.load(),tooltipUpdateCalls.load(),tooltipUpdateHookCode);
    logger().info("[item-icons] update={} render={} batchRoute={} tooltipFont={} tooltipPaint={} (actual screen draws logged separately)",slotUpdateHook,slotHook,batchHook,tooltipFontHook,tooltipPaintHook);
    logger().info("[item-icons] flatPasses={} flying={} clone={} cursor=controller-group-match",passesHook,flyingHook,cloneHook);
    listener=ll::event::EventBus::getInstance().emplaceListener<ll::event::AfterUIRenderEvent>([](ll::event::AfterUIRenderEvent& event) {
        if (tooltipDiagUntil.load(std::memory_order_relaxed)) tooltipTrace("frame","UI",shooter::tooltipShiftHeld());
        if (!shooter::worldToken()) return;
        auto const& tree=event.screenView().mVisualTree;
        if (!tree || !std::string_view(*tree->mRootControlName).ends_with(".hud_screen")) return;
        try { draw(event.uiRenderContext()); }
        catch (std::exception const& e) { if (!warned.exchange(true)) logger().warn("[hud] draw failed: {}",e.what()); }
    });
}
void onPackReload() {
    {
        std::lock_guard lock(tooltipDiagMutex);
        tooltipStyleItems.clear();
    }
    std::lock_guard lock(cacheMutex);
    guiIconBatches.clear();
    releaseTextures();
    boundPackGeneration=0;
    tooltipPackGeneration=0;
    countAt=-1; ammoGun.clear();
    clearTooltipCaches(); tooltipWorld=0; tooltipImages.clear();
    slotIdentities.clear();
    slotWorkbenchIds.clear();
    slotCustomBlockStacks.clear();
}
void releaseWorld(IClientInstance const* client) {
    {
        std::lock_guard hintLock(displayCaseHintMutex);
        displayCaseHint = {};
    }
    {
        std::lock_guard toastLock(toastMutex);
        hudToast          = {};
        targetDamageWorld = 0;
        lastTargetHitMs   = -1;
        targetDamageTotal = 0.0;
    }
    {
        std::lock_guard kLock(killAmountMutex);
        killAmount.reset();
        killAmountWorld = 0;
    }
    std::lock_guard lock(cacheMutex);
    if (tooltipBackground && tooltipBackground->key.client==reinterpret_cast<uintptr_t>(client)) tooltipBackground.reset();
    if (clientOwner && clientOwner!=reinterpret_cast<uintptr_t>(client)) return;
    guiIconBatches.clear();
    releaseTextures(); world=0; clientOwner=0; boundPackGeneration=0; tooltipPackGeneration=0; countAt=-1; ammoGun.clear(); marker={};
    heatScale=.25f;
    clearTooltipCaches(); tooltipWorld=0; tooltipImages.clear();
    slotIdentities.clear();
    slotWorkbenchIds.clear();
    slotCustomBlockStacks.clear();
    cursorDiagnostics.clear();
    iconDrawCounts.clear();
    std::lock_guard queueLock(queueMutex); pending.clear();
}
void showDisplayCaseHint(bool locked) {
    std::lock_guard lock(displayCaseHintMutex);
    displayCaseHint = DisplayCaseHintState{true, locked, nowMs() + 2000};
}
void showToast(std::string text, int64_t durationMs, uint32_t colorRgb) {
    if (!enabled.load(std::memory_order_relaxed) || text.empty()) return;
    int64_t const clamped = std::clamp<int64_t>(durationMs, 100, 30000);
    int64_t const now     = nowMs();
    std::lock_guard lock(toastMutex);
    hudToast = HudToastState{true, std::move(text), now + clamped, clamped, colorRgb & 0xFFFFFFu};
}
void showLocalizedToast(
    std::string const&       key,
    std::vector<std::string> args,
    std::string const&       ammoIdArg,
    int64_t                  durationMs,
    uint32_t                 colorRgb
) {
    if (!enabled.load(std::memory_order_relaxed) || key.empty()) return;
    if (key == "message.tacz.target_minecart.hit" && args.size() >= 2) {
        try {
            double const dmg = std::stod(args[0]);
            if (std::isfinite(dmg)) {
                uint64_t const curWorld = shooter::worldToken();
                int64_t const  now      = nowMs();
                int64_t const  windowMs = std::max<int64_t>(10, config::clientConfig().damageCounterResetTime);
                std::lock_guard lock(toastMutex);
                if (targetDamageWorld == curWorld && lastTargetHitMs >= 0 && (now - lastTargetHitMs) <= windowMs) {
                    targetDamageTotal += dmg;
                } else {
                    targetDamageWorld = curWorld;
                    targetDamageTotal = dmg;
                }
                lastTargetHitMs = now;
                args[0]         = fmt::format("{:.1f}", targetDamageTotal);
            }
        } catch (...) {}
    }
    auto const lang   = getI18n().getCurrentLanguage();
    auto const locale = lang->getFullLanguageCode();
    auto const packs  = TaczMod::getInstance().gunPacksSnapshot();

    if (!ammoIdArg.empty()) {
        std::string ammoName = ammoIdArg;
        if (packs) {
            if (auto ammoId = pack::ResourceId::parse(ammoIdArg)) {
                std::string localizedAmmo = pack::itemName(*packs, {pack::ItemKind::Ammo, *ammoId}, locale);
                if (!localizedAmmo.empty()) ammoName = std::move(localizedAmmo);
            }
        }
        std::string const rawPattern   = packs ? packs->localize(key, locale) : key;
        size_t const      placeholders = countFormatPlaceholders(rawPattern);
        if (args.empty() || args.size() < placeholders) {
            args.insert(args.begin(), std::move(ammoName));
        } else if (args[0].empty() || args[0] == ammoIdArg) {
            args[0] = std::move(ammoName);
        }
    }

    std::string pattern = packs ? packs->localize(key, locale) : key;
    if (pattern.empty() || pattern == key) {
        std::string vanilla = getI18n().get(key, args, lang);
        if (!vanilla.empty() && vanilla != key) {
            showToast(std::move(vanilla), durationMs, colorRgb);
            return;
        }
    }
    showToast(formatToastArgs(std::move(pattern), args), durationMs, colorRgb);
}
void rememberTooltipIcons(std::string text,std::vector<std::string> icons) {
    auto generation=shooter::worldToken(); if (!enabled || !generation || icons.empty()) return;
    auto packGeneration=TaczMod::getInstance().gunPacks().generation();
    bool const showId=currentShowTaczId();
    std::lock_guard lock(cacheMutex);
    if (tooltipWorld!=generation || tooltipPackGeneration!=packGeneration || tooltipShowTaczId!=showId) clearTooltipCaches();
    tooltipWorld=generation; tooltipPackGeneration=packGeneration; tooltipShowTaczId=showId;
    if (tooltipIcons.size()>=16) tooltipIcons.clear();
    tooltipIcons[std::move(text)]=std::move(icons);
}
void rememberTooltip(std::string text,std::string icon) {
    if (icon.empty()) return;
    rememberTooltipIcons(std::move(text),std::vector<std::string>{std::move(icon)});
}
void rememberRichTooltip(std::string text,pack::RichTooltip rich) {
    auto generation=shooter::worldToken(); if (!enabled || !generation || text.empty() || rich.empty()) return;
    auto packGeneration=TaczMod::getInstance().gunPacks().generation();
    bool const showId=currentShowTaczId();
    std::lock_guard lock(cacheMutex);
    if (tooltipWorld!=generation || tooltipPackGeneration!=packGeneration || tooltipShowTaczId!=showId) clearTooltipCaches();
    tooltipWorld=generation; tooltipPackGeneration=packGeneration; tooltipShowTaczId=showId;
    richTooltips.insert_or_assign(std::move(text),CachedRichTooltip{std::move(rich),++richTooltipUse});
    while (richTooltips.size()>RichTooltipCacheLimit) {
        auto oldest=std::min_element(richTooltips.begin(),richTooltips.end(),[](auto const& a,auto const& b) {
            return a.second.lastUsed<b.second.lastUsed;
        });
        if (oldest==richTooltips.end()) break;
        richTooltips.erase(oldest);
    }
}
void rememberAttachmentTooltip(pack::AttachmentTooltipVariants variants) {
    rememberAttachmentTooltip(std::move(variants),{});
}
void rememberAttachmentTooltip(pack::AttachmentTooltipVariants variants,pack::AttachmentRichTooltip attachment) {
    auto generation=shooter::worldToken(); if (!enabled || !generation) return;
    auto packGeneration=TaczMod::getInstance().gunPacks().generation();
    bool const showId=currentShowTaczId();
    std::lock_guard lock(cacheMutex);
    if (tooltipWorld!=generation || tooltipPackGeneration!=packGeneration || tooltipShowTaczId!=showId) clearTooltipCaches();
    tooltipWorld=generation; tooltipPackGeneration=packGeneration; tooltipShowTaczId=showId;
    auto collapsed=attachmentTooltips.find(variants.collapsed);
    auto expanded=attachmentTooltips.find(variants.expanded);
    if (collapsed!=attachmentTooltips.end() && expanded!=attachmentTooltips.end() && collapsed->second==expanded->second) {
        auto& cached=*collapsed->second;
        if (cached.variants.collapsed==variants.collapsed && cached.variants.expanded==variants.expanded) {
            cached.lastUsed=++attachmentTooltipUse;
            return;
        }
    }
    auto id=pack::decodeTooltipIdentityMarker(variants.collapsed);
    if (!id) id=pack::decodeTooltipIdentityMarker(variants.expanded);
    storeAttachmentTooltipLocked(generation,packGeneration,showId,id,std::move(variants),std::move(attachment));
}
void traceTooltipGeneration(std::string const& id,bool shift) { tooltipTrace("generate",id,shift); }
void rememberTooltipStyleItem(std::string const& text,pack::ItemKind kind) {
    if (!tooltipStyleActive() || text.empty() || text.size()>TooltipStyleMaxTextBytes) return;
    auto const generation=shooter::worldToken();
    std::lock_guard lock(tooltipDiagMutex);
    if (!generation || !tooltipStyleActive()) return;
    if (tooltipStyleWorld!=generation) {
        tooltipStyleWorld=generation;
        tooltipStyleItems.clear();
    }
    if (tooltipStyleItems.size()>=32 && !tooltipStyleItems.contains(text)) tooltipStyleItems.erase(tooltipStyleItems.begin());
    tooltipStyleItems.insert_or_assign(text,kind);
}
void disable() {
    if (hudConfigListenerId) {
        config::removeClientListener(hudConfigListenerId);
        hudConfigListenerId = 0;
    }
    enabled=false;
    guiIconBatchReady=false;
    if (guiItemHook) PackGuiItem::unhook(); guiItemHook=false;
    if (guiItemChunkHook) PackGuiItemChunk::unhook(); guiItemChunkHook=false;
    if (guiBatchBeginHook) PackGuiBatchBegin::unhook(); guiBatchBeginHook=false;
    if (guiBatchEndHook) PackGuiBatchEnd::unhook(); guiBatchEndHook=false;
    {
        std::lock_guard lock(tooltipDiagMutex);
        tooltipDiagUntil=0;
        tooltipStyleRemaining=0;
        tooltipStyleItems.clear();
    }
    if (slotHook) PackSlotIcon::unhook(); slotHook=false;
    if (slotUpdateHook) PackSlotUpdate::unhook(); slotUpdateHook=false;
    if (batchHook) PackSlotBatch::unhook(); batchHook=false;
    if (passesHook) PackSlotPasses::unhook(); passesHook=false;
    if (flyingHook) PackFlyingIcon::unhook(); flyingHook=false;
    if (cloneHook) PackSlotClone::unhook(); cloneHook=false;
    if (tooltipFontHook) PackTooltipFont::unhook(); tooltipFontHook=false;
    if (tooltipPaintHook) PackTooltipPaint::unhook(); tooltipPaintHook=false;
    if (tooltipUpdateHook.exchange(false)) {
        bool removed=PackTooltipUpdate::unhook();
        logger().info("[tooltip] unhook update={} calls={}",removed,tooltipUpdateCalls.load());
    }
    if (listener) ll::event::EventBus::getInstance().removeListener(listener);
    listener=nullptr;
    {
        std::lock_guard hintLock(displayCaseHintMutex);
        displayCaseHint = {};
    }
    {
        std::lock_guard toastLock(toastMutex);
        hudToast          = {};
        targetDamageWorld = 0;
        lastTargetHitMs   = -1;
        targetDamageTotal = 0.0;
    }
    {
        std::lock_guard kLock(killAmountMutex);
        killAmount.reset();
        killAmountWorld = 0;
    }
    std::lock_guard lock(cacheMutex);
    tooltipBackground.reset();
    guiIconBatches.clear();
    releaseTextures(); world=0; clientOwner=0; countAt=-1; marker={};
    clearTooltipCaches(); tooltipWorld=0; tooltipImages.clear();
    slotIdentities.clear();
    slotWorkbenchIds.clear();
    slotCustomBlockStacks.clear();
    cursorDiagnostics.clear();
    iconDrawCounts.clear();
    std::lock_guard queueLock(queueMutex); pending.clear();
}
} // namespace tacz::client::hud
