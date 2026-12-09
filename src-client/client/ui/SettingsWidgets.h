#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "model/SettingsLayout.h"

class MinecraftUIRenderContext;

namespace tacz::client::settings::ui {

struct Rgb {
    float r, g, b;
};

namespace palette {
inline constexpr Rgb panel{0.063f, 0.067f, 0.075f};
inline constexpr Rgb white{1.f, 1.f, 1.f};
inline constexpr Rgb text{1.f, 1.f, 1.f};
inline constexpr Rgb dim{0.706f, 0.722f, 0.714f};
inline constexpr Rgb faint{0.498f, 0.522f, 0.514f};
inline constexpr Rgb accent{0.424f, 0.765f, 0.286f};
inline constexpr Rgb accentDeep{0.235f, 0.522f, 0.153f};
inline constexpr Rgb off{0.282f, 0.286f, 0.290f};
inline constexpr Rgb keyFill{0.169f, 0.173f, 0.176f};
inline constexpr Rgb keyEdge{0.353f, 0.357f, 0.361f};
inline constexpr Rgb warning{1.f, 0.761f, 0.290f};
inline constexpr Rgb danger{0.54f, 0.18f, 0.16f};
inline constexpr Rgb dangerEdge{0.85f, 0.33f, 0.30f};
inline constexpr Rgb dangerText{1.f, 0.70f, 0.68f};
inline constexpr Rgb knobOn{1.f, 1.f, 1.f};
inline constexpr Rgb knobOff{0.816f, 0.820f, 0.831f};
inline constexpr Rgb shade{0.f, 0.f, 0.f};
inline constexpr Rgb controlEdge{0.18f, 0.18f, 0.19f};
inline constexpr Rgb gripOn{0.71f, 0.71f, 0.72f};
inline constexpr Rgb gripOff{0.60f, 0.61f, 0.62f};
} // namespace palette

namespace opacity {
inline constexpr float screen   = 0.80f;
inline constexpr float floating = 0.97f;
} // namespace opacity

enum class Align { Left, Right, Center };
enum class ButtonKind { Plain, Primary };
enum class KeyTone { Plain, Outline, Filled, Fixed };

float drawScale();
struct DrawScale {
    float previous;
    explicit DrawScale(float scale);
    ~DrawScale();
    DrawScale(DrawScale const&)            = delete;
    DrawScale& operator=(DrawScale const&) = delete;
};

float drawOpacity();
struct DrawOpacity {
    float previous;
    explicit DrawOpacity(float value);
    ~DrawOpacity();
    DrawOpacity(DrawOpacity const&)            = delete;
    DrawOpacity& operator=(DrawOpacity const&) = delete;
};

float boxTextInset();
float textWidth(MinecraftUIRenderContext& ctx, std::string_view text);
float textWidthScaled(MinecraftUIRenderContext& ctx, std::string_view text, float scale);

void fill(MinecraftUIRenderContext& ctx, float x, float y, float width, float height, Rgb color, float alpha = 1.f);
void frame(MinecraftUIRenderContext& ctx, float x, float y, float width, float height, Rgb color, float alpha = 1.f);
void panel(MinecraftUIRenderContext& ctx, float left, float top, float width, float height, float alpha = opacity::screen);

void label(
    MinecraftUIRenderContext& ctx,
    float                     x,
    float                     y,
    float                     width,
    std::string               text,
    Rgb                       color = palette::text,
    Align                     align = Align::Left
);

void labelScaled(
    MinecraftUIRenderContext& ctx,
    float                     x,
    float                     y,
    float                     width,
    std::string               text,
    float                     scale,
    Rgb                       color  = palette::text,
    Align                     align  = Align::Left,
    bool                      shadow = true
);

void rowBackground(MinecraftUIRenderContext& ctx, float left, float top, float width, float height, bool selected, bool hovered);

void toggleSwitch(MinecraftUIRenderContext& ctx, float x, float y, bool on, bool enabled = true);
void slider(MinecraftUIRenderContext& ctx, float x, float y, float width, float fraction, bool active = false, bool enabled = true);
inline constexpr float SwitchWidth      = 18.f;
inline constexpr float SwitchHeight     = 9.f;
inline constexpr float SliderKnobWidth  = 6.f;
inline constexpr float SliderKnobHeight = 10.f;
inline constexpr float SliderTrackH     = 4.f;
inline constexpr float CapHeight        = 11.f;

void arrow(MinecraftUIRenderContext& ctx, float x, float y, bool left, Rgb color = palette::dim);

void drawButton(
    MinecraftUIRenderContext& ctx,
    float                     x,
    float                     y,
    float                     w,
    float                     h,
    std::string               text,
    bool                      hovered,
    ButtonKind                kind    = ButtonKind::Plain,
    bool                      enabled = true
);

void drawDangerButton(
    MinecraftUIRenderContext& ctx,
    float                     x,
    float                     y,
    float                     w,
    float                     h,
    std::string               text,
    bool                      hovered,
    bool                      armed
);

struct StepperLook {
    model::settings_ui::NumberInput const* editing     = nullptr;
    bool                                   warn        = false;
    int                                    hot         = 0;
    bool                                   lowEnabled  = true;
    bool                                   highEnabled = true;
    float                                  cell        = 11.f;
    Rgb                                    ink         = palette::text;
    float                                  pointerX    = -1.f;
    float                                  pointerY    = -1.f;
};

void drawStepper(
    MinecraftUIRenderContext& ctx,
    float                     x,
    float                     top,
    float                     w,
    float                     h,
    bool                      numeric,
    std::string               text,
    StepperLook const&        look = {}
);

void drawFieldBox(MinecraftUIRenderContext& ctx, float x, float y, float w, float h, bool editing);
void caretBar(MinecraftUIRenderContext& ctx, float x, float top, float height, Rgb color = palette::text);
void drawEditField(
    MinecraftUIRenderContext&           ctx,
    float                               x,
    float                               top,
    float                               height,
    float                               width,
    model::settings_ui::TextEdit const& input,
    Align                               align     = Align::Left,
    Rgb                                 color     = palette::text,
    bool                                shadow    = true,
    size_t                              compStart = 0,
    size_t                              compEnd   = 0
);

float keycapsWidth(MinecraftUIRenderContext& ctx, std::vector<std::string> const& keys);
float keycaps(
    MinecraftUIRenderContext&       ctx,
    float                           x,
    float                           y,
    float                           width,
    std::vector<std::string> const& keys,
    KeyTone                         tone = KeyTone::Plain
);

void drawScrollbar(
    MinecraftUIRenderContext& ctx,
    float                     x,
    float                     top,
    float                     track,
    float                     thumbTop,
    float                     thumb,
    bool                      hot
);

void drawTipBox(MinecraftUIRenderContext& ctx, float x, float y, float w, float h, bool warns = false);

} // namespace tacz::client::settings::ui
