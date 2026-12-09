#include "client/ui/RefitButtons.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include "mc/client/gui/CaretMeasureData.h"
#include "mc/client/gui/Font.h"
#include "mc/client/gui/TextMeasureData.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/world/item/ItemStack.h"
#include "gun/AttachmentVariants.h"
#include "mod/TaczMod.h"
#include "model/RefitButtons.h"
#include "model/RefitSounds.h"

namespace tacz::client::refit::buttons {
namespace {
namespace mb = tacz::model::refitbuttons;
namespace gr = tacz::gun::refit;
namespace laser = tacz::gun::laser;
using tacz::model::refit::Rect;

constexpr uint32_t ButtonFill = 0x222222, ButtonText = 0xF3EFE0; // FlatColorButton: 0xAF222222 fill, 0xFFF3EFE0 frame and text
constexpr float ButtonAlpha = 0xAF / 255.f;
constexpr float TextHeight = 8;

struct Cache {
    std::string signature;
    mb::Group variants, adapters;
    bool hasAdapters = false;
};
struct State {
    mb::Panel panel;
    mb::Drag drag;
    mb::LaserEditor editor;
    Cache cache;
    float scale = 1;
    int laserTarget = -1; // target whose sliders are on screen
    int dragTarget = -1;
} st;

std::string tr(std::string const& key, std::string const& locale) {
    return TaczMod::getInstance().gunPacks().localize(key, locale);
}

mce::Color rgb(uint32_t value, float alpha = 1.f) {
    return mce::Color{static_cast<float>((value >> 16) & 0xFF) / 255.f, static_cast<float>((value >> 8) & 0xFF) / 255.f,
        static_cast<float>(value & 0xFF) / 255.f, alpha};
}

void fill(MinecraftUIRenderContext& context, Rect r, uint32_t color, float alpha = 1.f) {
    if (r.w <= 0 || r.h <= 0) return;
    context.fillRectangle(RectangleArea{r.x, r.x + r.w, r.y, r.y + r.h}, rgb(color), alpha);
}

void frame(MinecraftUIRenderContext& context, Rect r, uint32_t color) {
    fill(context, {r.x, r.y, r.w, 1}, color);
    fill(context, {r.x, r.bottom() - 1, r.w, 1}, color);
    fill(context, {r.x, r.y + 1, 1, r.h - 2}, color);
    fill(context, {r.right() - 1, r.y + 1, 1, r.h - 2}, color);
}

void drawText(MinecraftUIRenderContext& context, Font& font, float x, float y, std::string value, mce::Color color, float scale) {
    TextMeasureData const measure{scale, 0, false, false, false, ::ui::TextAlignment::Left};
    CaretMeasureData const caret{-1, false};
    context.drawText(font, RectangleArea{x, x + 260, y, y + 10}, std::move(value), color, 1, ::ui::TextAlignment::Left, measure, caret);
}

// Track (hue gradient, or white to the current hue), then the thumb in the colour it selects.
void drawSlider(MinecraftUIRenderContext& context, Rect track, mb::Slider which, double value, double hue) {
    fill(context, track, ButtonFill);
    Rect inner = track.h >= 6 && track.w >= 6 ? tacz::model::refit::inset(track, 1) : track;
    int const steps = std::clamp(static_cast<int>(inner.w), 1, 48);
    for (int i = 0; i < steps; ++i) {
        float x0 = inner.x + inner.w * static_cast<float>(i) / static_cast<float>(steps);
        float x1 = inner.x + inner.w * static_cast<float>(i + 1) / static_cast<float>(steps);
        fill(context, {x0, inner.y, x1 - x0, inner.h}, static_cast<uint32_t>(mb::trackColor(which, hue, (i + 0.5) / steps)));
    }
    Rect thumb = mb::thumbRect(track, value);
    fill(context, thumb, ButtonText);
    fill(context, tacz::model::refit::inset(thumb, 1), static_cast<uint32_t>(mb::trackColor(which, hue, laser::sliderValue(value))));
}

Upload toUpload(mb::Upload const& u) {
    return {u.target == mb::GunTarget ? std::string() : gr::slotType(u.target), u.hue, u.saturation};
}

void applyDrag(float x) {
    if (st.drag.active == mb::Slider::None) return;
    if (st.laserTarget < 0 || st.laserTarget != st.dragTarget) { st.drag.end(); return; }
    if (auto value = st.drag.value(st.panel, x)) st.editor.set(st.laserTarget, st.drag.active, *value);
}
} // namespace

void update(tacz::model::refit::Layout const& layout, glm::vec2 size, Held const& held, std::string const& locale) {
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto gunId = held.state.gunId.toString();
    gun::NbtReader read = [&](std::vector<std::string> const& path, std::string const& key, int mode) {
        return nbt::readNbt(held.stack.mUserData.get(), path, key, mode);
    };
    constexpr int Slots = tacz::model::refit::SlotCount;
    st.scale = layout.scale;

    std::array<std::string, Slots + 1> owners;
    for (int i = 0; i < Slots; ++i) owners[static_cast<size_t>(i)] = held.installedId[static_cast<size_t>(i)];
    owners[mb::GunTarget] = gunId + "|" + (held.state.displayId ? held.state.displayId->toString() : std::string());
    st.editor.reconcile(owners);

    bool const slotOk = !held.overview && held.selected >= 0 && held.selected < Slots; // Java: no selected slot in the overview
    std::string const type = slotOk ? gr::slotType(held.selected) : std::string();
    std::string const installed = slotOk ? held.installedId[static_cast<size_t>(held.selected)] : std::string();

    mb::Inputs in;
    in.slot = slotOk ? held.selected : -1;
    if (slotOk) {
        auto signature = gunId + "|" + locale + "|" + std::to_string(packs.generation()) + "|" + type + "|" + installed
            + "|" + gun::variant::stored(read, type).value_or("-") + "|" + gun::adapter::stored(read, type).value_or("-");
        if (signature != st.cache.signature) {
            st.cache = {};
            st.cache.signature = std::move(signature);
            if (!installed.empty())
                st.cache.variants = mb::variantGroup(gr::listVariants(packs, installed, type, read, locale), tr(gr::VariantDefaultKey, locale));
            auto adapters = gr::listAdapters(packs, held.state.gunId, type, installed, read, locale);
            st.cache.hasAdapters = !adapters.choices.empty();
            st.cache.adapters = mb::adapterGroup(adapters, tr(gr::AdapterNoneKey, locale));
        }
        in.variants = st.cache.variants;
        in.adapters = st.cache.adapters;
        in.hasAdapters = st.cache.hasAdapters;
    }

    // One colour editor at a time (the sliders share a place). Overview: the gun's own colour (Java AttachmentType.NONE),
    // falling back to the laser attachment of the selected slot when the gun's display has no editable laser.
    int target = -1;
    gr::LaserState laserState;
    if (held.overview) {
        pack::GunDisplay const* gunDisplay = nullptr;
        if (held.state.displayId) gunDisplay = packs.gunDisplay(*held.state.displayId);
        if (!gunDisplay && held.entry.index.display) gunDisplay = packs.gunDisplay(*held.entry.index.display);
        laserState = gr::laserState(gunDisplay ? &gunDisplay->raw : nullptr, read, "");
        if (laserState.available) target = mb::GunTarget;
    }
    if (target < 0 && slotOk && !installed.empty()) {
        nlohmann::json const* display = nullptr;
        if (auto id = pack::ResourceId::parse(installed))
            if (auto const* attachment = packs.attachment(*id); attachment && attachment->index.display)
                if (auto const* attachmentDisplay = packs.attachmentDisplay(*attachment->index.display)) display = &attachmentDisplay->raw;
        laserState = gr::laserState(display, read, type);
        if (laserState.available) target = held.selected;
    }
    in.sliders = target >= 0;

    st.panel = mb::build(layout, size.x, size.y, in);
    st.laserTarget = st.panel.slidersShown ? target : -1;
    if (target >= 0) st.editor.show(target, owners[static_cast<size_t>(target)], laserState.color, laserState.hsb);
}

bool covers(float x, float y) { return mb::hit(st.panel, x, y).kind != mb::HitKind::None; }

bool overSlider(float x, float y) { return tacz::model::refitsounds::sliderReleaseClicks(mb::hit(st.panel, x, y).kind); }

Action press(float x, float y, bool enabled) {
    Action action;
    auto hit = mb::hit(st.panel, x, y);
    if (hit.kind == mb::HitKind::None) return action;
    action.consumed = true;
    if (hit.kind == mb::HitKind::Button) {
        auto const& button = st.panel.buttons[static_cast<size_t>(hit.button)];
        if (!button.enabled || st.panel.slot < 0) return action;
        action.clicked = true;
        if (!enabled) return action;
        action.kind = button.target == mb::Target::Variant ? Action::Kind::SetVariant : Action::Kind::SetAdapter;
        action.type = gr::slotType(st.panel.slot);
        action.id = button.id;
        return action;
    }
    if (st.laserTarget >= 0 && st.drag.begin(st.panel, x, y)) {
        st.dragTarget = st.laserTarget;
        applyDrag(x);
    }
    return action;
}

void drag(float pointerX) { applyDrag(pointerX); }
void release() { st.drag.end(); }

std::vector<Upload> takeUploads(bool all) {
    std::vector<Upload> out;
    for (auto const& u : st.editor.takeDirty(all ? -1 : st.laserTarget)) out.push_back(toUpload(u));
    return out;
}

std::optional<int> previewLaserColor(std::string_view slotType) {
    auto target = slotType.empty() ? std::optional{mb::GunTarget} : gr::typeIndex(slotType);
    if (!target) return std::nullopt;
    auto entry = st.editor.get(*target);
    if (!entry || (!entry->dirty && !entry->awaitingItemColor)) return std::nullopt;
    return laser::rgb(laser::encode(entry->hue, entry->saturation));
}

std::optional<std::string> draw(MinecraftUIRenderContext& context, Font& font, glm::vec2 pointer, bool enabled, std::string const& locale) {
    if (st.panel.buttons.empty() && !st.panel.slidersShown) return std::nullopt;
    float const k = st.scale;
    mce::Color const white{1.f, 1.f, 1.f, 1.f};
    auto measure = [&](std::string const& value) { return static_cast<float>(context.getLineLength(font, value, k, false)); };
    struct Label { float x, y; std::string value; bool live; };
    std::vector<Label> labels;
    std::optional<std::string> tip;

    for (auto const& b : st.panel.buttons) {
        bool const hover = b.rect.contains(pointer.x, pointer.y), live = enabled && b.enabled;
        fill(context, b.rect, ButtonFill, live ? ButtonAlpha : ButtonAlpha * .6f);
        if (hover && live) frame(context, b.rect, ButtonText);
        if (hover && !tip && !b.tooltipKey.empty()) tip = tr(b.tooltipKey, locale);
        auto value = tacz::model::refit::fitText(b.label, std::max(1.f, b.rect.w - 4 * k), measure);
        if (value.empty()) continue;
        labels.push_back({std::floor(b.rect.x + (b.rect.w - measure(value)) / 2), std::floor(b.rect.y + (b.rect.h - TextHeight * k) / 2), std::move(value), live});
    }
    if (st.panel.slidersShown && st.laserTarget >= 0) {
        if (auto entry = st.editor.get(st.laserTarget)) {
            drawSlider(context, st.panel.hue, mb::Slider::Hue, entry->hue, entry->hue);
            drawSlider(context, st.panel.saturation, mb::Slider::Saturation, entry->saturation, entry->hue);
        }
    }
    context.flushImages(white, 1, HashedString{"ui_fillColor"});
    for (auto& label : labels) drawText(context, font, label.x, label.y, std::move(label.value), rgb(ButtonText, label.live ? 1.f : .5f), k);
    context.flushText(0, std::nullopt);
    return tip;
}

void reset() { st = State{}; }

} // namespace tacz::client::refit::buttons
