#include "client/ui/GunDiagram.h"

#include <cmath>
#include <cstdint>
#include <tuple>
#include <utility>
#include <vector>
#include "mc/client/gui/CaretMeasureData.h"
#include "mc/client/gui/Font.h"
#include "mc/client/gui/TextMeasureData.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/core/string/HashedString.h"
#include "client/gameplay/ClientShooter.h"
#include "client/ui/RefitSounds.h"
#include "config/RuntimeConfig.h"
#include "mod/TaczMod.h"
#include "model/GunDiagram.h"
#include "pack/GunDiagramInputs.h"

namespace tacz::client::refit::diagram {
namespace {
namespace gd = tacz::model::gundiagram;
using gd::Rect;

bool panelHidden = gd::DefaultHidden; // Java HIDE_GUN_PROPERTY_DIAGRAMS: a static flag, kept for the whole session

struct Cached {
    std::string signature;
    gd::Panel panel;
    std::string fireTitle, fireMode;
    std::vector<std::string> titles;
} cached;

mce::Color rgb(uint32_t value) {
    return mce::Color{static_cast<float>((value >> 16) & 0xFF) / 255.f, static_cast<float>((value >> 8) & 0xFF) / 255.f,
        static_cast<float>(value & 0xFF) / 255.f, 1.f};
}

void fill(MinecraftUIRenderContext& context, Rect r, uint32_t color, float alpha = 1.f) {
    if (r.w <= 0 || r.h <= 0) return;
    context.fillRectangle(RectangleArea{r.x, r.x + r.w, r.y, r.y + r.h}, rgb(color), alpha);
}

void drawText(MinecraftUIRenderContext& context, Font& font, float x, float y, std::string value, uint32_t color, float scale) {
    TextMeasureData const measure{scale, 0, false, false, false, ::ui::TextAlignment::Left};
    CaretMeasureData const caret{-1, false};
    context.drawText(font, RectangleArea{x, x + 260, y, y + 10}, std::move(value), rgb(color), 1, ::ui::TextAlignment::Left, measure, caret);
}

float measure(MinecraftUIRenderContext& context, Font& font, std::string const& value, float scale) {
    return static_cast<float>(context.getLineLength(font, value, scale, false));
}

constexpr uint32_t PanelFill = 0x222222, FontColor = 0xCCCCCC, ButtonText = 0xF3EFE0;
constexpr float PanelAlpha = 0xAF / 255.f;

uint32_t tintColor(gd::Tint tint) {
    switch (tint) {
    case gd::Tint::Green: return 0x55FF55;
    case gd::Tint::Red: return 0xFF5555;
    }
    return FontColor;
}

std::string tr(std::string const& key, std::string const& locale) {
    return TaczMod::getInstance().gunPacks().localize(key, locale);
}

void rebuild(Held const& held, std::string const& locale) {
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto const  srvCfg = config::activeServerConfig();
    auto mode = shooter::displayedFireMode(held.state.gunId, held.slot, held.state.fireMode);
    std::string signature = held.state.gunId.toString() + "|" + locale + "|" + std::to_string(packs.generation())
        + "|" + std::to_string(mode ? static_cast<int>(*mode) : -1) + "|" + (held.state.barrel ? "B" : "-")
        + "|" + std::to_string(srvCfg.globalBulletSpeedModifier)
        + "|" + std::to_string(srvCfg.damageBaseMultiplier)
        + "|" + std::to_string(srvCfg.armorIgnoreBaseMultiplier)
        + "|" + std::to_string(srvCfg.headShotBaseMultiplier);
    for (auto const& id : held.state.attachments) signature += "|" + id;
    if (signature == cached.signature) return;
    cached = {};
    cached.signature = std::move(signature);
    cached.panel = gd::panel(pack::gunDiagramInputs(
        packs,
        held.entry.data,
        held.state.attachments,
        mode,
        held.state.barrel,
        static_cast<float>(srvCfg.globalBulletSpeedModifier),
        static_cast<float>(srvCfg.damageBaseMultiplier),
        static_cast<float>(srvCfg.armorIgnoreBaseMultiplier),
        static_cast<float>(srvCfg.headShotBaseMultiplier)
    ));
    cached.fireTitle = tr(cached.panel.fireTitleKey, locale);
    cached.fireMode = tr(cached.panel.fireModeKey, locale);
    for (auto const& row : cached.panel.rows) cached.titles.push_back(tr(row.titleKey, locale));
}

gd::Layout currentLayout(glm::vec2 size, float rightLimit) { return gd::layout(size.x, size.y, rightLimit, panelHidden); }

void button(MinecraftUIRenderContext& context, Font& font, gd::Layout const& l, Rect r, std::string const& label, bool hover, float k,
    std::vector<std::tuple<float, float, std::string>>& labels) {
    fill(context, r, PanelFill, PanelAlpha);
    if (hover) for (auto const& edge : gd::borderRects(r)) fill(context, edge, ButtonText);
    float width = measure(context, font, label, k);
    labels.emplace_back(std::floor(r.x + (r.w - width) / 2), gd::buttonTextY(l, r), label);
}

} // namespace

std::optional<std::string> draw(MinecraftUIRenderContext& context, Font& font, glm::vec2 size, float rightLimit,
    glm::vec2 pointer, Held const& held, std::string const& locale) {
    auto l = currentLayout(size, rightLimit);
    if (!l.visible) return std::nullopt;
    float const k = l.scale;
    auto target = gd::hit(l, pointer.x, pointer.y);
    std::vector<std::tuple<float, float, std::string>> labels;
    mce::Color const white{1.f, 1.f, 1.f, 1.f};

    if (panelHidden) {
        button(context, font, l, l.toggleButton, tr("gui.tacz.gun_refit.property_diagrams.show", locale), target == gd::Target::Toggle, k, labels);
    } else {
        rebuild(held, locale);
        fill(context, l.panel, PanelFill, PanelAlpha);
        auto const& rows = cached.panel.rows;
        for (size_t i = 0; i < rows.size(); ++i) {
            int line = static_cast<int>(i) + 1; // line 0 is the fire mode
            auto const& bar = rows[i].bar;
            fill(context, gd::barRect(l, line, 0, gd::BarW), 0x000000);
            fill(context, gd::barRect(l, line, 0, bar.base), 0xFFFFFF);
            if (bar.from != bar.to) fill(context, gd::barRect(l, line, bar.from, bar.to), bar.tint == gd::Tint::Red ? 0xFF5555 : 0x55FF55);
        }
        button(context, font, l, l.fireButton, "S", target == gd::Target::FireSelect, k, labels);
        button(context, font, l, l.toggleButton, tr("gui.tacz.gun_refit.property_diagrams.hide", locale), target == gd::Target::Toggle, k, labels);
    }
    context.flushImages(white, 1, HashedString{"ui_fillColor"});

    for (auto& [x, y, value] : labels) drawText(context, font, x, y, value, ButtonText, k);
    if (!panelHidden) {
        drawText(context, font, gd::fireTextX(l), gd::textY(l, 0), cached.fireTitle + cached.fireMode, FontColor, k);
        auto const& rows = cached.panel.rows;
        for (size_t i = 0; i < rows.size(); ++i) {
            float y = gd::textY(l, static_cast<int>(i) + 1);
            drawText(context, font, gd::nameX(l), y, cached.titles[i], FontColor, k);
            float x = gd::valueX(l);
            for (auto const& piece : gd::pieces(rows[i].value)) {
                drawText(context, font, x, y, piece.text, tintColor(piece.tint), k);
                x += measure(context, font, piece.text, k);
            }
        }
    }
    context.flushText(0, std::nullopt);

    if (target == gd::Target::FireSelect) return tr("gui.tacz.gun_refit.property_diagrams.fire_mode.switch", locale);
    return std::nullopt;
}

bool click(glm::vec2 size, float rightLimit, float x, float y) {
    auto l = currentLayout(size, rightLimit);
    switch (gd::hit(l, x, y)) {
    case gd::Target::FireSelect: sounds::click(); shooter::requestFireSelect(); return true;
    case gd::Target::Toggle: sounds::click(); panelHidden = !panelHidden; return true;
    case gd::Target::None: break;
    }
    return false;
}

} // namespace tacz::client::refit::diagram
