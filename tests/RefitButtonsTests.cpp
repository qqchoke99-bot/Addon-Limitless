#include <doctest/doctest.h>
#include "model/RefitButtons.h"

using namespace tacz::model::refitbuttons;
namespace gr = tacz::gun::refit;
namespace laser = tacz::gun::laser;
using tacz::model::refit::layout;

namespace {
gr::VariantList variantList(std::string selected = "") {
    gr::VariantList list;
    list.standardSelected = selected.empty();
    for (auto id : {"tacz:red", "tacz:blue"}) {
        gr::VariantChoice c;
        c.id = id; c.name = std::string("Name ") + id;
        c.tooltipKey = std::string(id) == "tacz:blue" ? "tip.blue" : "";
        c.selected = selected == id;
        list.choices.push_back(c);
    }
    return list;
}
gr::AdapterList adapterList(bool noneEnabled = true, bool riserEnabled = true) {
    gr::AdapterList list;
    list.noneSelected = false;
    list.noneEnabled = noneEnabled;
    if (!noneEnabled) list.noneDisabledReasonKey = gr::AdapterRequiresUnloadKey;
    gr::AdapterChoice c;
    c.id = "tacz:riser"; c.name = "Riser"; c.selected = true; c.enabled = riserEnabled; c.tooltipKey = "tip.riser";
    if (!riserEnabled) c.disabledReasonKey = gr::AdapterRequiresUnloadKey;
    list.choices.push_back(c);
    return list;
}
Inputs sample(bool variants, bool adapters, bool sliders, int slot = 0) {
    Inputs in;
    in.slot = slot;
    in.hasAdapters = adapters;
    if (variants) in.variants = variantGroup(variantList("tacz:blue"), "Standard");
    if (adapters) in.adapters = adapterGroup(adapterList(), "None");
    in.sliders = sliders;
    return in;
}
std::vector<Button> of(Panel const& p, Target t) {
    std::vector<Button> out;
    for (auto const& b : p.buttons) if (b.target == t) out.push_back(b);
    return out;
}
}

TEST_CASE("variant group lists Standard first and marks the selection") {
    auto none = variantGroup(variantList(), "Standard");
    REQUIRE(none.choices.size() == 3);
    CHECK(none.choices[0].label == "> Standard");
    CHECK(none.choices[0].id.empty());
    CHECK(none.choices[1].label == "Name tacz:red");
    auto blue = variantGroup(variantList("tacz:blue"), "Standard");
    CHECK(blue.choices[0].label == "Standard");
    CHECK(blue.choices[2].label == "> Name tacz:blue");
    CHECK(blue.choices[2].id == "tacz:blue");
    CHECK(blue.choices[2].tooltipKey == "tip.blue");
    CHECK(blue.choices[1].tooltipKey.empty());
    CHECK(variantGroup(gr::VariantList{}, "Standard").choices.empty());
}

TEST_CASE("adapter group disables what the installed attachment would not allow and says why") {
    auto group = adapterGroup(adapterList(false, false), "None");
    REQUIRE(group.choices.size() == 2);
    CHECK(group.choices[0].label == "None");
    CHECK_FALSE(group.choices[0].enabled);
    CHECK(group.choices[0].tooltipKey == gr::AdapterRequiresUnloadKey);
    CHECK(group.choices[1].label == "> Riser");
    CHECK_FALSE(group.choices[1].enabled);
    CHECK(group.choices[1].tooltipKey == gr::AdapterRequiresUnloadKey);
    auto open = adapterGroup(adapterList(), "None");
    CHECK(open.choices[0].enabled);
    CHECK(open.choices[0].tooltipKey.empty());
    CHECK(open.choices[1].tooltipKey == "tip.riser");
    gr::AdapterList noKey = adapterList(false, true);
    noKey.noneDisabledReasonKey.clear();
    CHECK(adapterGroup(noKey, "None").choices[0].tooltipKey == gr::AdapterRequiresUnloadKey);
    CHECK(adapterGroup(gr::AdapterList{}, "None").choices.empty());
}

TEST_CASE("columns sit at the Java coordinates on a roomy window") {
    auto l = layout(1000, 600);
    REQUIRE(l.scale == 1.f);
    auto p = build(l, 1000, 600, sample(true, true, true, 2));
    auto adapters = of(p, Target::Adapter), variants = of(p, Target::Variant);
    REQUIRE(adapters.size() == 2);
    REQUIRE(variants.size() == 3);
    CHECK(adapters[0].rect == tacz::model::refit::Rect{888, 50, 78, 12}); // width-30-78-4
    CHECK(adapters[1].rect == tacz::model::refit::Rect{888, 63, 78, 12});
    CHECK(variants[0].rect == tacz::model::refit::Rect{806, 42, 78, 12}); // adapterX - 78 - 4
    CHECK(variants[2].rect == tacz::model::refit::Rect{806, 68, 78, 12});
    CHECK(variants[1].choice == 1);
    CHECK(p.slot == 2);
}

TEST_CASE("without adapters the variant column ends at the selected slot's right edge") {
    auto l = layout(1000, 600);
    auto first = of(build(l, 1000, 600, sample(true, false, false, 0)), Target::Variant);
    REQUIRE_FALSE(first.empty());
    // Java: startX + 18 - 78 = 910, which overlaps the attachment list at x 970; we stop at the list's left edge.
    CHECK(first[0].rect.x == 970 - 78);
    CHECK(first[0].rect.right() == 970);
    auto third = of(build(l, 1000, 600, sample(true, false, false, 2)), Target::Variant);
    CHECK(third[0].rect.x == 970 - 36 + 18 - 78); // identical to Java for every other slot
    CHECK(third[0].rect.y == 42);
}

TEST_CASE("an adapter column moves the variant column even when the adapter list is empty for display") {
    auto l = layout(1000, 600);
    Inputs in = sample(true, false, false, 1);
    in.hasAdapters = true;
    auto p = build(l, 1000, 600, in);
    CHECK(of(p, Target::Adapter).empty());
    CHECK(of(p, Target::Variant)[0].rect.x == 806);
}

TEST_CASE("sliders are 120x16 at width-140 and height-64, hue above saturation") {
    auto l = layout(1000, 600);
    auto p = build(l, 1000, 600, sample(false, false, true, -1));
    REQUIRE(p.slidersShown);
    CHECK(p.hue == tacz::model::refit::Rect{860, 536, 120, 16});
    CHECK(p.saturation == tacz::model::refit::Rect{860, 554, 120, 16});
    CHECK(p.buttons.empty());
    CHECK_FALSE(build(l, 1000, 600, sample(false, false, false, -1)).slidersShown);
}

TEST_CASE("no selected slot means no button columns") {
    auto l = layout(1000, 600);
    auto p = build(l, 1000, 600, sample(true, true, false, -1));
    CHECK(p.buttons.empty());
}

TEST_CASE("sliders keep clear of the attachment list on a short window") {
    // 1000x290: the list (y 50..~212) is clear of y=226, nothing moves.
    auto roomy = build(layout(1000, 290), 1000, 290, sample(false, false, true, -1));
    REQUIRE(roomy.slidersShown);
    CHECK(roomy.hue.x == 860);
    // 1000x240: the block at y=176 would sit on top of the list column at x 970..988; sliders stop left of it.
    auto l = layout(1000, 240);
    auto p = build(l, 1000, 240, sample(false, false, true, -1));
    if (l.scale == 1.f) {
        REQUIRE(p.slidersShown);
        CHECK(p.hue.right() <= l.slots[0].x);
    }
    CHECK_FALSE(tacz::model::refitbuttons::intersects(p.hue, tacz::model::refit::Rect{l.entries[0].x, l.entries[0].y, l.entries[0].w, 8 * l.entries[0].h}));
}

TEST_CASE("small windows scale the columns and skip what does not fit") {
    auto l = layout(300, 200);
    REQUIRE(l.scale < 1.f);
    REQUIRE(l.scale > 0.f);
    auto p = build(l, 300, 200, sample(true, true, true, 3));
    for (auto const& b : p.buttons) {
        CHECK(b.rect.x >= 0);
        CHECK(b.rect.bottom() <= 200);
        CHECK(b.rect.w >= 1);
        CHECK(b.rect.right() <= l.slots[0].x + 1e-3f);
    }
    if (p.slidersShown) {
        CHECK(p.hue.x >= 0);
        CHECK(p.saturation.bottom() <= 200);
        for (auto const& b : p.buttons) {
            CHECK_FALSE(tacz::model::refitbuttons::intersects(b.rect, p.hue));
            CHECK_FALSE(tacz::model::refitbuttons::intersects(b.rect, p.saturation));
        }
    }
    // Too narrow for the variant column's left edge: skipped entirely, never partly off screen.
    auto narrow = layout(190, 200);
    auto q = build(narrow, 190, 200, sample(true, true, false, 0));
    for (auto const& b : q.buttons) CHECK(b.rect.x >= 0);
    // Degenerate windows build nothing and do not crash.
    CHECK(build(layout(0, 0), 0, 0, sample(true, true, true)).buttons.empty());
    CHECK_FALSE(build(layout(0, 0), 0, 0, sample(true, true, true)).slidersShown);
}

TEST_CASE("rows that would leave the window are dropped from the end of the column") {
    auto l = layout(1000, 600);
    Inputs in;
    in.slot = 0;
    gr::VariantList many;
    for (int i = 0; i < 60; ++i) { gr::VariantChoice c; c.id = "tacz:v" + std::to_string(i); c.name = c.id; many.choices.push_back(c); }
    in.variants = variantGroup(many, "Standard");
    auto p = build(l, 1000, 600, in);
    REQUIRE_FALSE(p.buttons.empty());
    CHECK(p.buttons.back().rect.bottom() <= 600);
    CHECK(p.buttons.size() == 43); // rows of 13 from y 42: the 43rd ends at 42 + 42*13 + 12 = 600
}

TEST_CASE("hits go to buttons and sliders and nothing else") {
    auto l = layout(1000, 600);
    auto p = build(l, 1000, 600, sample(true, true, true, 1));
    auto h = hit(p, 890, 55);
    CHECK(h.kind == HitKind::Button);
    CHECK(p.buttons[static_cast<size_t>(h.button)].target == Target::Adapter);
    CHECK(hit(p, 890, 62.5f).kind == HitKind::None); // the one unit gap between two buttons
    CHECK(hit(p, 900, 540).kind == HitKind::Hue);
    CHECK(hit(p, 900, 560).kind == HitKind::Saturation);
    CHECK(hit(p, 900, 553).kind == HitKind::None); // gap between the sliders
    CHECK(hit(p, 10, 10).kind == HitKind::None);
    auto hidden = build(l, 1000, 600, sample(false, false, false, 1));
    CHECK(hit(hidden, 900, 540).kind == HitKind::None);
}

TEST_CASE("slider value follows the pointer, clamped and snapped to 0.01") {
    tacz::model::refit::Rect track{100, 10, 120, 16};
    float pad = sliderPad(track);
    CHECK(pad == 2);
    CHECK(valueAt(track, 0) == 0);
    CHECK(valueAt(track, 100 + pad) == 0);
    CHECK(valueAt(track, 100 + 120 - pad) == 1);
    CHECK(valueAt(track, 500) == 1);
    CHECK(valueAt(track, 100 + pad + 58) == doctest::Approx(0.5));
    double v = valueAt(track, 100 + pad + 13.37f);
    CHECK(v == doctest::Approx(laser::sliderValue(13.37 / 116)));
    CHECK(std::round(v * 100) == doctest::Approx(v * 100));
    CHECK(valueAt({0, 0, 3, 16}, 1) == 0); // no travel
    auto thumb = thumbRect(track, 0.5);
    CHECK(thumb.w == 4);
    CHECK(thumb.x + thumb.w / 2 == doctest::Approx(100 + pad + 58));
    CHECK(thumbRect(track, 0).x == 100);
    CHECK(thumbRect(track, 1).right() == 220);
    CHECK(thumbRect(track, 7).right() == 220);
    CHECK(thumbRect(track, -1).x == 100);
}

TEST_CASE("track colours preview hue and the white to hue ramp") {
    CHECK(trackColor(Slider::Hue, 0, 0) == laser::hsbToRgb(0, 1, 1));
    CHECK(laser::rgb(trackColor(Slider::Hue, 0, 0)) == 0xFF0000);
    CHECK(laser::rgb(trackColor(Slider::Saturation, 0.5, 0)) == 0xFFFFFF);
    CHECK(laser::rgb(trackColor(Slider::Saturation, 0, 1)) == 0xFF0000);
    CHECK(trackColor(Slider::Hue, 0, 7) == trackColor(Slider::Hue, 0, 1));
}

TEST_CASE("a drag starts on a slider and follows the pointer until released") {
    auto l = layout(1000, 600);
    auto p = build(l, 1000, 600, sample(false, false, true, -1));
    Drag drag;
    CHECK_FALSE(drag.begin(p, 10, 10));
    CHECK(drag.active == Slider::None);
    CHECK_FALSE(drag.value(p, 900));
    REQUIRE(drag.begin(p, 900, 540));
    CHECK(drag.active == Slider::Hue);
    auto outside = drag.value(p, 5000); // keeps tracking outside the track and clamps
    REQUIRE(outside);
    CHECK(*outside == 1);
    CHECK(*drag.value(p, -5) == 0);
    REQUIRE(drag.begin(p, 900, 560));
    CHECK(drag.active == Slider::Saturation);
    drag.end();
    CHECK_FALSE(drag.value(p, 900));
    // Sliders hidden mid-drag (selection changed): no value.
    drag.begin(p, 900, 540);
    CHECK_FALSE(drag.value(build(l, 1000, 600, sample(false, false, false, -1)), 900));
}

TEST_CASE("laser editor uploads each changed target once and only when it leaves view") {
    LaserEditor editor;
    auto start = laser::decode(0xFF0000);
    auto e = editor.show(2, "tacz:laser", 0xFF0000, start);
    CHECK(e.hue == 0);
    CHECK(e.saturation == 1);
    CHECK_FALSE(editor.anyDirty());
    editor.set(2, Slider::Hue, 0.333);
    editor.set(2, Slider::Hue, 0.337);
    CHECK(editor.anyDirty());
    CHECK(editor.show(2, "tacz:laser", 0xFF0000, start).hue == doctest::Approx(0.34));
    CHECK(editor.takeDirty(2).empty()); // still the visible target
    auto up = editor.takeDirty(-1);
    REQUIRE(up.size() == 1);
    CHECK(up[0].target == 2);
    CHECK(up[0].hue == doctest::Approx(0.34));
    CHECK(up[0].saturation == 1);
    CHECK_FALSE(editor.anyDirty());
    CHECK(editor.takeDirty(-1).empty());
}

TEST_CASE("laser editor leaves unchanged targets alone and keeps the gun apart from attachments") {
    LaserEditor editor;
    editor.show(6, "tacz:gun", 0x00FF00, laser::decode(0x00FF00));
    editor.show(1, "tacz:laser", 0xFF0000, laser::decode(0xFF0000));
    editor.set(1, Slider::Saturation, 1.0); // same value: not a change
    CHECK_FALSE(editor.anyDirty());
    editor.set(6, Slider::Saturation, 0.5);
    editor.set(1, Slider::Hue, 0.5);
    auto first = editor.takeDirty(6);
    REQUIRE(first.size() == 1);
    CHECK(first[0].target == 1);
    auto rest = editor.takeDirty(-1);
    REQUIRE(rest.size() == 1);
    CHECK(rest[0].target == 6);
    CHECK(rest[0].hue == doctest::Approx(laser::sliderValue(laser::decode(0x00FF00).hue)));
    editor.set(9, Slider::Hue, 0.5); // unknown target is ignored
    editor.set(1, Slider::None, 0.5);
    CHECK_FALSE(editor.anyDirty());
}

TEST_CASE("laser editor drops edits of an attachment that is no longer installed") {
    LaserEditor editor;
    editor.show(1, "tacz:laser_a", 0xFF0000, laser::decode(0xFF0000));
    editor.set(1, Slider::Hue, 0.5);
    std::array<std::string, 7> owners{};
    owners[1] = "tacz:laser_a";
    editor.reconcile(owners);
    CHECK(editor.anyDirty());
    owners[1] = "tacz:laser_b";
    editor.reconcile(owners);
    CHECK_FALSE(editor.anyDirty());
    CHECK(editor.takeDirty(-1).empty());
    editor.show(1, "tacz:laser_b", 0x00FF00, laser::decode(0x00FF00));
    editor.set(1, Slider::Hue, 0.9);
    // A different owner on show() restarts from the stored colour.
    auto e = editor.show(1, "tacz:laser_c", 0x0000FF, laser::decode(0x0000FF));
    CHECK(e.hue == doctest::Approx(laser::sliderValue(laser::decode(0x0000FF).hue)));
    CHECK_FALSE(editor.anyDirty());
    owners[1] = "";
    editor.reconcile(owners);
    CHECK(editor.takeDirty(-1).empty());
}

TEST_CASE("a clean laser entry follows the item colour when the server changes it") {
    LaserEditor editor;
    editor.show(6, "tacz:gun", 0xFF0000, laser::decode(0xFF0000));
    auto e = editor.show(6, "tacz:gun", 0x0000FF, laser::decode(0x0000FF));
    CHECK(e.hue == doctest::Approx(laser::sliderValue(laser::decode(0x0000FF).hue)));
    // After our own upload lands the stored colour equals the slider encoding: positions stay.
    editor.set(6, Slider::Hue, 0.33);
    editor.takeDirty(-1);
    int sent = laser::encode(0.33, laser::sliderValue(laser::decode(0x0000FF).saturation));
    auto kept = editor.show(6, "tacz:gun", sent, laser::decode(sent));
    CHECK(kept.hue == doctest::Approx(0.33));
    // A dirty entry is never overwritten by what the item still says.
    editor.set(6, Slider::Hue, 0.8);
    CHECK(editor.show(6, "tacz:gun", 0x123456, laser::decode(0x123456)).hue == doctest::Approx(0.8));
}

TEST_CASE("laser upload requests carry the encoded colour for the gun and for slot targets") {
    auto gun = gr::laserColorRequest(5, 3, "tacz:ak47", "", 0.5, 1.0);
    CHECK(gun.kind == gr::Kind::SetLaserColor);
    CHECK(gun.arg == GunTarget);
    CHECK(gun.value == laser::encode(0.5, 1.0));
    CHECK(gr::valid(gun));
    auto slot = gr::laserColorRequest(6, 3, "tacz:ak47", "LASER", 0.25, 0.75);
    CHECK(slot.arg == *gr::typeIndex("LASER"));
    CHECK(slot.value == laser::encode(0.25, 0.75));
    CHECK(gr::valid(slot));
}
