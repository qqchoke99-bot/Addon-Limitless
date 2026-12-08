#pragma once
#include "pack/ItemTooltip.h"
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
class Font;
class IClientInstance;
class MinecraftUIRenderContext;
class NinePatchLayer;
namespace tacz::client::hud {
void load();
void enable();
void disable();
void onPackReload();
void releaseWorld(IClientInstance const* client); // only cached owners, no service lookup
void showDisplayCaseHint(bool locked);
void showToast(std::string text, int64_t durationMs = 2500, uint32_t colorRgb = 0xFFFFFF);
void showLocalizedToast(
    std::string const&       key,
    std::vector<std::string> args       = {},
    std::string const&       ammoIdArg  = {},
    int64_t                  durationMs = 2500,
    uint32_t                 colorRgb   = 0xFFFFFF
);
void rememberTooltip(std::string text,std::string icon);
void rememberTooltipIcons(std::string text,std::vector<std::string> icons);
void rememberRichTooltip(std::string text,pack::RichTooltip rich);
void traceTooltipGeneration(std::string const& id,bool shift);
void rememberAttachmentTooltip(pack::AttachmentTooltipVariants variants);
void rememberAttachmentTooltip(pack::AttachmentTooltipVariants variants,pack::AttachmentRichTooltip attachment);
void rememberTooltipStyleItem(std::string const& text,pack::ItemKind kind);
enum class TooltipSurface { Inventory, Refit };
bool drawRichTooltip(MinecraftUIRenderContext& context,Font& bitmapFont,pack::RichTooltip const& rich,
    float cursorX,float cursorY,float viewportW,float viewportH,float alpha,std::string_view id,
    TooltipSurface surface,NinePatchLayer const* layer=nullptr);
bool drawTooltip(MinecraftUIRenderContext& context,Font& bitmapFont,std::span<std::string const> lines,
    float cursorX,float cursorY,float viewportW,float viewportH,float alpha,std::string_view id,bool shift,
    TooltipSurface surface,NinePatchLayer const* layer=nullptr,std::span<std::string const> ammoIcons={});
bool drawTooltip(MinecraftUIRenderContext& context,Font& bitmapFont,std::span<std::string const> lines,
    float cursorX,float cursorY,float viewportW,float viewportH,float alpha,std::string_view id,bool shift,
    TooltipSurface surface,NinePatchLayer const* layer,std::string_view ammoIcon);
bool drawAttachmentTooltip(MinecraftUIRenderContext& context,Font& bitmapFont,pack::AttachmentRichTooltip const& attachment,
    float cursorX,float cursorY,float viewportW,float viewportH,float alpha,std::string_view id,bool shift,
    TooltipSurface surface,NinePatchLayer const* layer=nullptr);
} // namespace tacz::client::hud
