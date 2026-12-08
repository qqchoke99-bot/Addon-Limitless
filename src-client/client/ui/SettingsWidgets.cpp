#include "client/ui/SettingsWidgets.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include "mc/client/game/IClientInstance.h"
#include "mc/client/game/IMinecraftGame.h"
#include "mc/client/gui/CaretMeasureData.h"
#include "mc/client/gui/Font.h"
#include "mc/client/gui/FontHandle.h"
#include "mc/client/gui/FontRepository.h"
#include "mc/client/gui/TextAlignment.h"
#include "mc/client/gui/TextMeasureData.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/input/RectangleArea.h"
#include "mc/locale/I18n.h"
#include "mc/locale/Localization.h"

namespace tacz::client::settings::ui {
namespace {

constexpr mce::Color WhiteMce{1.f, 1.f, 1.f, 1.f};
float                currentScale   = 1.f;
float                currentOpacity = 1.f;

mce::Color toMce(Rgb value, float alpha = 1.f) { return {value.r, value.g, value.b, alpha}; }

Font& fontOf(FontHandle const& handle) {
    if (!handle.mIsDummyHandle) {
        if (auto repo = static_cast<Bedrock::NonOwnerPointer<FontRepository> const&>(handle.mFontRepository)) {
            auto const& fonts =
                static_cast<std::vector<gsl::not_null<std::shared_ptr<Font>>> const&>(repo->mLoadedFonts);
            uint64_t const id = handle.mFontId;
            if (id < fonts.size()) return *fonts[id].get();
        }
    }
    return *static_cast<std::shared_ptr<Font> const&>(handle.mDefaultFont);
}

Font& defaultFont(MinecraftUIRenderContext& ctx) {
    return fontOf(ctx.mClient.getMinecraftGame_DEPRECATED().getFontRepository()->getFontFromFontType("default"));
}

bool japaneseLocale() {
    return getI18n().getCurrentLanguage()->getFullLanguageCode().starts_with("ja");
}

void drawRun(
    MinecraftUIRenderContext& ctx,
    Font&                     font,
    float                     x,
    float                     y,
    float                     width,
    std::string               text,
    Rgb                       value,
    ::ui::TextAlignment       align,
    float                     size
) {
    if (currentOpacity <= 0.f || text.empty()) return;
    float const           s = currentScale;
    TextMeasureData const measure{size * s, 0.0f, false, false, false, align};
    CaretMeasureData const caret{-1, false};
    mce::Color            ink = toMce(value, currentOpacity);
    ctx.drawText(
        font,
        RectangleArea{x * s, (x + std::max(4.f, width)) * s, y * s, (y + 14.f * size) * s},
        std::move(text),
        ink,
        currentOpacity,
        align,
        measure,
        caret
    );
}

} // namespace

float drawScale() { return currentScale; }
DrawScale::DrawScale(float scale) : previous(currentScale) {
    currentScale = (std::isfinite(scale) && scale > 0.f) ? scale : 1.f;
}
DrawScale::~DrawScale() { currentScale = previous; }

float drawOpacity() { return currentOpacity; }
DrawOpacity::DrawOpacity(float value) : previous(currentOpacity) {
    currentOpacity = std::isfinite(value) ? (std::clamp(value, 0.f, 1.f) * previous) : previous;
}
DrawOpacity::~DrawOpacity() { currentOpacity = previous; }

float boxTextInset() { return japaneseLocale() ? 0.f : 1.f; }

float textWidth(MinecraftUIRenderContext& ctx, std::string_view text) {
    if (text.empty()) return 0.f;
    return static_cast<float>(defaultFont(ctx).getLineLength(text, 1.0f, false));
}

float textWidthScaled(MinecraftUIRenderContext& ctx, std::string_view text, float scale) {
    if (text.empty()) return 0.f;
    float const sz = (std::isfinite(scale) && scale > 0.f) ? scale : 1.f;
    return static_cast<float>(defaultFont(ctx).getLineLength(text, sz, false));
}

void fill(MinecraftUIRenderContext& ctx, float x, float y, float width, float height, Rgb color, float alpha) {
    if (width <= 0.f || height <= 0.f || currentOpacity <= 0.f) return;
    float const s = currentScale;
    ctx.fillRectangle(
        RectangleArea{x * s, (x + width) * s, y * s, (y + height) * s},
        toMce(color, 1.f),
        std::clamp(alpha, 0.f, 1.f) * currentOpacity
    );
    ctx.flushImages(WhiteMce, 1.f, HashedString{"ui_fillColor"});
}

void frame(MinecraftUIRenderContext& ctx, float x, float y, float width, float height, Rgb color, float alpha) {
    if (width < 2.f || height < 2.f) {
        fill(ctx, x, y, width, height, color, alpha);
        return;
    }
    fill(ctx, x, y, width, 1.f, color, alpha);
    fill(ctx, x, y + height - 1.f, width, 1.f, color, alpha);
    fill(ctx, x, y + 1.f, 1.f, height - 2.f, color, alpha);
    fill(ctx, x + width - 1.f, y + 1.f, 1.f, height - 2.f, color, alpha);
}

void panel(MinecraftUIRenderContext& ctx, float left, float top, float width, float height, float alpha) {
    fill(ctx, left, top, width, height, palette::panel, alpha);
}

void label(MinecraftUIRenderContext& ctx, float x, float y, float width, std::string text, Rgb color, Align align) {
    labelScaled(ctx, x, y, width, std::move(text), 1.f, color, align, true);
}

void labelScaled(
    MinecraftUIRenderContext& ctx,
    float                     x,
    float                     y,
    float                     width,
    std::string               text,
    float                     scale,
    Rgb                       color,
    Align                     align,
    bool                      shadow
) {
    if (!(scale > 0.f) || !std::isfinite(scale)) scale = 1.f;
    auto fitted = model::settings_ui::fitLabel(text, width, [&](std::string_view part) {
        return textWidthScaled(ctx, part, scale);
    });
    if (fitted.empty()) return;
    auto& font = defaultFont(ctx);
    auto const nativeAlign = align == Align::Right ? ::ui::TextAlignment::Right
                           : align == Align::Center ? ::ui::TextAlignment::Center
                                                    : ::ui::TextAlignment::Left;
    if (shadow) {
        float const offset = 0.5f * scale;
        drawRun(
            ctx,
            font,
            x + offset,
            y + offset,
            width,
            fitted,
            Rgb{color.r * 0.25f, color.g * 0.25f, color.b * 0.25f},
            nativeAlign,
            scale
        );
    }
    drawRun(ctx, font, x, y, width, std::move(fitted), color, nativeAlign, scale);
}

void rowBackground(MinecraftUIRenderContext& ctx, float left, float top, float width, float height, bool selected, bool hovered) {
    if (selected) {
        fill(ctx, left, top, width, height, palette::accent, 0.16f);
        frame(ctx, left, top, width, height, palette::accent, 0.90f);
    } else if (hovered) {
        fill(ctx, left, top, width, height, palette::white, 0.07f);
    }
}

void toggleSwitch(MinecraftUIRenderContext& ctx, float x, float y, bool on, bool enabled) {
    float const w = SwitchWidth;
    float const h = SwitchHeight;
    DrawOpacity const dim{enabled ? 1.f : 0.45f};
    fill(ctx, x, y, w, h, on ? palette::accentDeep : palette::off);
    frame(ctx, x, y, w, h, on ? palette::accent : palette::controlEdge);
    float const knob  = h - 2.f;
    float const knobX = on ? (x + w - 1.f - knob) : (x + 1.f);
    fill(ctx, knobX, y + 1.f, knob, knob, on ? palette::knobOn : palette::knobOff);
    fill(ctx, knobX, y + 1.f + knob - 2.f, knob, 2.f, on ? palette::gripOn : palette::gripOff);
}

void slider(MinecraftUIRenderContext& ctx, float x, float y, float width, float fraction, bool active, bool enabled) {
    if (width < SliderKnobWidth + 2.f) return;
    DrawOpacity const dim{enabled ? 1.f : 0.45f};
    fraction           = std::clamp(std::isfinite(fraction) ? fraction : 0.f, 0.f, 1.f);
    float const knobX  = x + (width - SliderKnobWidth) * fraction;
    float const trackY = y + (SliderKnobHeight - SliderTrackH) * 0.5f;
    float const split  = knobX + SliderKnobWidth * 0.5f;
    fill(ctx, x, trackY, split - x, SliderTrackH, palette::accentDeep);
    fill(ctx, split, trackY, x + width - split, SliderTrackH, palette::off);
    frame(ctx, x, trackY, width, SliderTrackH, palette::controlEdge);
    fill(ctx, x + 1.f, trackY, std::max(0.f, split - x - 1.f), 1.f, palette::accent);
    fill(ctx, knobX, y, SliderKnobWidth, SliderKnobHeight, active ? palette::white : palette::knobOn);
    fill(ctx, knobX, y + SliderKnobHeight - 2.f, SliderKnobWidth, 2.f, palette::gripOff);
    frame(ctx, knobX, y, SliderKnobWidth, SliderKnobHeight, palette::controlEdge);
}

void arrow(MinecraftUIRenderContext& ctx, float x, float y, bool left, Rgb color) {
    for (int i = 0; i < 3; ++i) {
        fill(
            ctx,
            left ? (x + static_cast<float>(i)) : (x + 2.f - static_cast<float>(i)),
            y + 2.f - static_cast<float>(i),
            1.f,
            1.f + 2.f * static_cast<float>(i),
            color
        );
    }
}

void drawButton(
    MinecraftUIRenderContext& ctx,
    float                     x,
    float                     y,
    float                     w,
    float                     h,
    std::string               text,
    bool                      hovered,
    ButtonKind                kind,
    bool                      enabled
) {
    bool const primary = enabled && kind == ButtonKind::Primary;
    fill(ctx, x, y, w, h, primary ? palette::accentDeep : palette::keyFill);
    if (enabled && hovered) fill(ctx, x, y, w, h, palette::white, 0.10f);
    frame(ctx, x, y, w, h, primary ? palette::accent : palette::keyEdge);
    Rgb const ink = enabled ? palette::text : palette::faint;
    labelScaled(ctx, x, y + (h - 10.f) * 0.5f + boxTextInset() - 1.f, w, std::move(text), 1.f, ink, Align::Center, true);
}

void drawDangerButton(
    MinecraftUIRenderContext& ctx,
    float                     x,
    float                     y,
    float                     w,
    float                     h,
    std::string               text,
    bool                      hovered,
    bool                      armed
) {
    bool const red = armed || hovered;
    fill(ctx, x, y, w, h, armed ? palette::danger : palette::keyFill);
    if (hovered) fill(ctx, x, y, w, h, palette::white, 0.10f);
    frame(ctx, x, y, w, h, red ? palette::dangerEdge : palette::keyEdge);
    Rgb const ink = (red && !armed) ? palette::dangerText : palette::text;
    labelScaled(ctx, x, y + (h - 10.f) * 0.5f + boxTextInset() - 1.f, w, std::move(text), 1.f, ink, Align::Center, true);
}

void drawStepper(
    MinecraftUIRenderContext& ctx,
    float                     x,
    float                     top,
    float                     w,
    float                     h,
    bool                      numeric,
    std::string               text,
    StepperLook const&        look
) {
    float const aw    = look.cell;
    float const textY = top + (h - 10.f) * 0.5f + boxTextInset();
    Rgb const   ink   = look.warn ? palette::warning : look.ink;
    int         hot   = look.hot;
    if (!hot && look.pointerY >= top && look.pointerY < top + h) {
        if (look.pointerX >= x && look.pointerX < x + aw) hot = -1;
        else if (look.pointerX >= x + w - aw && look.pointerX < x + w) hot = 1;
    }
    for (int side = 0; side < 2; ++side) {
        float const cx      = side ? (x + w - aw) : x;
        bool const  enabled = side ? look.highEnabled : look.lowEnabled;
        int const   dir     = side ? 1 : -1;
        fill(ctx, cx, top, aw, h, palette::keyFill);
        if (enabled && hot == dir) fill(ctx, cx, top, aw, h, palette::white, 0.10f);
        Rgb const mark = !enabled ? palette::faint : (hot == dir ? palette::text : palette::dim);
        if (numeric) label(ctx, cx, textY, aw, side ? "+" : "-", mark, Align::Center);
        else arrow(ctx, cx + std::floor((aw - 3.f) * 0.5f), top + std::floor((h - 5.f) * 0.5f), side == 0, mark);
    }
    frame(ctx, x, top, w, h, look.editing ? palette::accent : (look.warn ? palette::warning : palette::keyEdge));
    if (look.editing) {
        drawEditField(ctx, x + aw + 1.f, top + (h - 12.f) * 0.5f, 12.f, w - 2.f * aw - 2.f, *look.editing, Align::Center, ink);
    } else {
        label(ctx, x + aw + 1.f, textY, w - 2.f * aw - 2.f, std::move(text), ink, Align::Center);
    }
}

void drawFieldBox(MinecraftUIRenderContext& ctx, float x, float y, float w, float h, bool editing) {
    fill(ctx, x, y, w, h, palette::shade, 0.55f);
    frame(ctx, x, y, w, h, editing ? palette::accent : palette::keyEdge);
}

void caretBar(MinecraftUIRenderContext& ctx, float x, float top, float height, Rgb color) {
    auto const ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()
                    )
                        .count();
    if ((ms / 530) % 2 == 0) {
        fill(ctx, std::floor(x), top + 1.f, 1.f, std::max(4.f, height - 2.f), color);
    }
}

void drawEditField(
    MinecraftUIRenderContext&           ctx,
    float                               x,
    float                               top,
    float                               height,
    float                               width,
    model::settings_ui::TextEdit const& input,
    Align                               align,
    Rgb                                 color,
    bool                                shadow,
    size_t                              compStart,
    size_t                              compEnd
) {
    float const y = top + (height - 10.f) * 0.5f + boxTextInset();
    if (input.text.empty()) {
        float const cx = align == Align::Center ? (x + width * 0.5f) : x;
        caretBar(ctx, cx, top, height, color);
        return;
    }

    size_t const clampedCaret = std::min(input.caret, input.text.size());
    compStart                 = std::min(compStart, input.text.size());
    compEnd                   = std::clamp(compEnd, compStart, input.text.size());
    bool const   hasComp      = (compEnd > compStart);
    size_t const caretPos     = clampedCaret;

    float const totalW  = textWidth(ctx, input.text);
    float const prefixW = textWidth(ctx, std::string_view(input.text).substr(0, caretPos));

    float drawX = x;
    if (align == Align::Center && totalW <= width) {
        drawX = x + (width - totalW) * 0.5f;
    } else if (prefixW > width - 2.f) {
        drawX = x + (width - 2.f) - prefixW;
    }

    std::string shown = input.text;
    size_t      skip  = 0;
    while (skip < shown.size() && drawX + textWidth(ctx, std::string_view(shown).substr(0, skip)) < x - 1.f) {
        skip = model::settings_ui::utf8::nextCodepoint(shown, skip);
    }
    if (skip > 0 && skip < shown.size()) {
        drawX += textWidth(ctx, std::string_view(shown).substr(0, skip));
        shown.erase(0, skip);
    }
    size_t const beforeFitLen = shown.size();
    shown = model::settings_ui::fitLabel(shown, width, [&](std::string_view part) { return textWidth(ctx, part); });

    if (input.allSelected && !hasComp) {
        float const hlW = std::min(width, textWidth(ctx, shown));
        fill(ctx, drawX, top + 1.f, hlW, std::max(4.f, height - 2.f), palette::accent, 0.35f);
    }
    labelScaled(ctx, drawX, y, width - (drawX - x), shown, 1.f, color, Align::Left, shadow);

    if (hasComp) {
        size_t const rawVisEnd  = skip + std::min(beforeFitLen, shown.size());
        size_t const visCompBeg = std::max(skip, compStart);
        size_t const visCompEnd = std::min(rawVisEnd, compEnd);
        if (visCompEnd > visCompBeg) {
            float const compOff = textWidth(ctx, std::string_view(input.text).substr(skip, visCompBeg - skip));
            float const compW   = textWidth(ctx, std::string_view(input.text).substr(visCompBeg, visCompEnd - visCompBeg));
            float const ulX     = std::max(x, drawX + compOff);
            float const ulR     = std::min(x + width, drawX + compOff + compW);
            if (ulR > ulX) {
                fill(ctx, ulX, top + height - 2.f, ulR - ulX, 1.f, palette::accent, 0.90f);
            }
        }
    }

    if (!input.allSelected || hasComp) {
        float const caretX       = std::clamp(x + prefixW - std::max(0.f, prefixW - (width - 2.f)), x, x + width - 1.f);
        float const visualCaretX = (align == Align::Center && totalW <= width) ? (drawX + prefixW) : caretX;
        caretBar(ctx, visualCaretX, top, height, color);
    }
}

float keycapsWidth(MinecraftUIRenderContext& ctx, std::vector<std::string> const& keys) {
    float w = 0.f;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (i) w += 6.f;
        w += textWidth(ctx, keys[i]) + 6.f;
    }
    return w;
}

float keycaps(
    MinecraftUIRenderContext&       ctx,
    float                           x,
    float                           y,
    float                           width,
    std::vector<std::string> const& keys,
    KeyTone                         tone
) {
    bool const filled = tone == KeyTone::Filled;
    bool const fixed  = tone == KeyTone::Fixed;
    Rgb const  edge   = fixed ? palette::faint : (tone == KeyTone::Plain ? palette::keyEdge : palette::warning);
    Rgb const  ink    = fixed ? palette::faint
                              : (tone == KeyTone::Outline ? palette::warning : (filled ? palette::panel : palette::text));
    float      used   = 0.f;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (i) {
            if (used + 6.f > width) break;
            label(ctx, x + used, y + boxTextInset(), 6.f, "+", palette::faint, Align::Center);
            used += 6.f;
        }
        float const capW = std::min(textWidth(ctx, keys[i]) + 6.f, width - used);
        if (capW < 8.f) break;
        if (!fixed) fill(ctx, x + used, y, capW, CapHeight, filled ? palette::warning : palette::keyFill);
        frame(ctx, x + used, y, capW, CapHeight, edge);
        if (!fixed) fill(ctx, x + used + 1.f, y + CapHeight - 2.f, capW - 2.f, 1.f, palette::shade, filled ? 0.25f : 0.50f);
        labelScaled(ctx, x + used + 3.f, y + boxTextInset(), capW - 5.f, keys[i], 1.f, ink, Align::Left, !filled);
        used += capW;
    }
    return used;
}

void drawScrollbar(MinecraftUIRenderContext& ctx, float x, float top, float track, float thumbTop, float thumb, bool hot) {
    fill(ctx, x, top, 2.f, track, palette::white, 0.14f);
    fill(ctx, x, thumbTop, 2.f, thumb, palette::white, hot ? 0.70f : 0.45f);
}

void drawTipBox(MinecraftUIRenderContext& ctx, float x, float y, float w, float h, bool warns) {
    ctx.flushText(0.f, std::nullopt);
    fill(ctx, x, y, w, h, palette::panel, opacity::floating);
    frame(ctx, x, y, w, h, warns ? palette::warning : palette::keyEdge);
}

} // namespace tacz::client::settings::ui
