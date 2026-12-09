#include <doctest/doctest.h>
#include "gun/AttachmentExchange.h"
#include "model/RefitScreenModel.h"
#include "pack/BuiltInAttachments.h"
#include "pack/GunPackParser.h"

using namespace tacz::model::refit;

namespace {
bool inside(Rect const& inner, float w, float h) {
    return inner.w <= 0 || inner.h <= 0 || (inner.x >= 0 && inner.y >= 0 && inner.right() <= w && inner.bottom() <= h);
}
bool overlap(Rect const& a, Rect const& b) {
    return a.w > 0 && a.h > 0 && b.w > 0 && b.h > 0 && a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom();
}
std::pair<float, float> center(Rect const& r) { return {r.x + r.w / 2, r.y + r.h / 2}; }
void checkFits(Layout const& l, float w, float h) {
    CAPTURE(w);
    CAPTURE(h);
    for (auto const& r : l.slots) CHECK(inside(r, w, h));
    for (auto const& r : l.unloadButtons) CHECK(inside(r, w, h));
    for (auto const& r : l.entries) CHECK(inside(r, w, h));
    for (auto const* r : {&l.pageUp, &l.pageDown, &l.message}) CHECK(inside(*r, w, h));
    for (auto const& r : l.slots) { CHECK(r.x >= 0); CHECK(r.y >= 0); CHECK(r.w >= 0); CHECK(r.h >= 0); }
    for (int i = 1; i < SlotCount; ++i) CHECK_FALSE(overlap(l.slots[i - 1], l.slots[i]));
    for (int i = 1; i < PerPage; ++i) CHECK_FALSE(overlap(l.entries[i - 1], l.entries[i]));
    for (int i = 0; i < SlotCount; ++i) {
        CHECK_FALSE(overlap(l.slots[i], l.unloadButtons[i]));
        CHECK_FALSE(overlap(l.unloadButtons[i], l.entries[0]));
        for (auto const& e : l.entries) CHECK_FALSE(overlap(l.slots[i], e));
    }
    for (auto const& e : l.entries) { CHECK_FALSE(overlap(e, l.pageUp)); CHECK_FALSE(overlap(e, l.pageDown)); }
    CHECK_FALSE(overlap(l.pageUp, l.pageDown));
    CHECK_FALSE(overlap(l.message, l.entries[0]));
}
InventoryEntry entry(int slot, std::string type, int sort, std::string name, bool allowed = true, int count = 1) {
    InventoryEntry e;
    e.slot = slot;
    e.count = count;
    e.isAttachment = true;
    e.type = std::move(type);
    e.allowed = allowed;
    e.sort = sort;
    e.name = std::move(name);
    return e;
}
}

TEST_CASE("refit layout matches the Java GunRefitScreen geometry on a normal window") {
    auto l = layout(427, 240);
    CHECK(l.scale == 1);
    for (int i = 0; i < SlotCount; ++i) {
        CHECK(l.slots[i].x == 427 - 30 - 18 * i); // first slot at width-30, each next 18 further left
        CHECK(l.slots[i].y == 10);
        CHECK(l.slots[i].w == 18);
        CHECK(l.slots[i].h == 18);
        CHECK(l.unloadButtons[i] == Rect{l.slots[i].x + 5, 10 + 18 + 2, 8, 8});
    }
    for (int i = 0; i < PerPage; ++i) CHECK(l.entries[i] == Rect{427 - 30, 50.f + 18 * i, 18, 18});
    CHECK(l.pageUp == Rect{427 - 30, 40, 18, 8});
    CHECK(l.pageDown == Rect{427 - 30, 50 + 18 * 8 + 2, 18, 8});
    CHECK(layout(1920, 1080).slots[0].x == 1890);
}

TEST_CASE("refit layout slot order and spacing") {
    for (auto [w, h] : {std::pair{427.f, 240.f}, {854.f, 480.f}, {320.f, 180.f}, {640.f, 360.f}}) {
        auto l = layout(w, h);
        for (int i = 1; i < SlotCount; ++i) {
            CAPTURE(w);
            CHECK(l.slots[i - 1].x - l.slots[i].x == l.slots[0].w); // exact whole-unit spacing, 18 at scale 1
            CHECK(l.slots[i].y == l.slots[0].y);
        }
        CHECK(l.slots[SlotCount - 1].x >= 0);
    }
    // the column sits under the first slot
    auto l = layout(500, 300);
    CHECK(l.entries[0].x == l.slots[0].x);
    CHECK(l.pageUp.x == l.slots[0].x);
}

TEST_CASE("refit layout fits every window size") {
    for (auto [w, h] : {std::pair{427.f, 240.f}, {854.f, 480.f}, {1920.f, 1080.f}, {640.f, 360.f}, {320.f, 180.f}, {240.f, 135.f},
                        {160.f, 90.f}, {120.f, 204.f}, {119.f, 203.f}, {121.f, 205.f}, {100.f, 400.f}, {400.f, 100.f}, {60.f, 40.f},
                        {8.f, 8.f}, {1.f, 1.f}, {0.f, 0.f}, {-5.f, -5.f}}) {
        auto l = layout(w, h);
        checkFits(l, std::max(0.f, w), std::max(0.f, h));
    }
}

TEST_CASE("refit layout keeps the Java sizes down to the reference window and shrinks uniformly below it") {
    auto exact = layout(ReferenceWidth, ReferenceHeight);
    CHECK(exact.scale == 1);
    CHECK(exact.slots[SlotCount - 1].x == 0);
    CHECK(exact.pageDown.bottom() == ReferenceHeight);
    auto small = layout(60, 102); // half of the reference window
    CHECK(small.scale == doctest::Approx(0.5f));
    CHECK(small.slots[0].w == 9);
    CHECK(small.slots[0].x == 45);
    CHECK(small.slots[SlotCount - 1].x == 0);
    CHECK(small.entries[PerPage - 1].bottom() <= 102);
    CHECK(layout(60, 40).scale < small.scale);
}

TEST_CASE("refit layout degenerate sizes yield no clickable rectangles") {
    for (auto [w, h] : {std::pair{0.f, 0.f}, {-5.f, -5.f}}) {
        auto l = layout(w, h);
        for (auto const& r : l.slots) CHECK_FALSE(r.contains(0, 0));
        for (auto const& r : l.entries) CHECK_FALSE(r.contains(0, 0));
        CHECK_FALSE(l.pageUp.contains(0, 0));
    }
}

TEST_CASE("refit paging boundaries") {
    CHECK(pageCount(0) == 1);
    CHECK(pageCount(1) == 1);
    CHECK(pageCount(8) == 1);
    CHECK(pageCount(9) == 2);
    CHECK(pageCount(16) == 2);
    CHECK(pageCount(17) == 3);
    CHECK(pageCount(-3) == 1);
    CHECK(clampPage(-1, 20) == 0);
    CHECK(clampPage(5, 20) == 2);
    CHECK(clampPage(1, 0) == 0);
    CHECK(pageBegin(1, 20) == 8);
    CHECK(pageSize(0, 20) == 8);
    CHECK(pageSize(2, 20) == 4);
    CHECK(pageSize(9, 20) == 4); // a stale page clamps to the last one
    CHECK(pageSize(0, 0) == 0);
    CHECK(pageSize(0, 3) == 3);
    CHECK(pageSize(1, 16) == 8);
}

TEST_CASE("refit hit testing: slots, unload, entries and pager") {
    auto l = layout(854, 480);
    HitState s;
    s.allowed = {true, true, true, true, false, true};
    s.installed = {true, false, true, false, true, false};
    s.selected = 0;
    s.page = 0; s.total = 20;

    auto [sx, sy] = center(l.slots[1]);
    CHECK(hit(l, s, sx, sy) == Hit{HitKind::Slot, 1});
    auto [ux, uy] = center(l.unloadButtons[0]);
    CHECK(hit(l, s, ux, uy) == Hit{HitKind::Unload, 0});
    s.selected = 2; // the unload button belongs to the selected slot only
    CHECK(hit(l, s, ux, uy).kind == HitKind::None);
    auto [u2x, u2y] = center(l.unloadButtons[2]);
    CHECK(hit(l, s, u2x, u2y) == Hit{HitKind::Unload, 2});
    s.selected = 1; // nothing installed in the selected slot: no unload button
    auto [u1x, u1y] = center(l.unloadButtons[1]);
    CHECK(hit(l, s, u1x, u1y).kind == HitKind::None);
    s.selected = 4; // installed but not allowed: neither the slot nor its unload button
    auto [dx, dy] = center(l.slots[4]);
    CHECK(hit(l, s, dx, dy).kind == HitKind::None);
    auto [d4x, d4y] = center(l.unloadButtons[4]);
    CHECK(hit(l, s, d4x, d4y).kind == HitKind::None);
    s.selected = 0;

    auto [ex, ey] = center(l.entries[7]);
    CHECK(hit(l, s, ex, ey) == Hit{HitKind::Entry, 7});
    s.page = 2; // 4 entries on the last page
    auto [e3x, e3y] = center(l.entries[3]);
    CHECK(hit(l, s, e3x, e3y) == Hit{HitKind::Entry, 3});
    auto [e4x, e4y] = center(l.entries[4]);
    CHECK(hit(l, s, e4x, e4y).kind == HitKind::None);

    auto [pdx, pdy] = center(l.pageDown);
    CHECK(hit(l, s, pdx, pdy).kind == HitKind::None); // already on the last page
    auto [pux, puy] = center(l.pageUp);
    CHECK(hit(l, s, pux, puy).kind == HitKind::PageUp);
    s.page = 0;
    CHECK(hit(l, s, pux, puy).kind == HitKind::None); // first page has no up
    CHECK(hit(l, s, pdx, pdy).kind == HitKind::PageDown);
    s.total = 5;
    CHECK(hit(l, s, pdx, pdy).kind == HitKind::None); // one page: no pager at all
    CHECK(hit(l, s, -10, -10).kind == HitKind::None);
}

TEST_CASE("refit hit testing: the unload button wins over an overlapping slot") {
    Layout l;
    l.slots[0] = {10, 10, 18, 18};
    l.unloadButtons[0] = {12, 12, 8, 8};
    HitState s;
    s.allowed = {true, true, true, true, true, true};
    s.installed = {true, false, false, false, false, false};
    s.selected = 0;
    CHECK(hit(l, s, 15, 15) == Hit{HitKind::Unload, 0});
    CHECK(hit(l, s, 25, 25) == Hit{HitKind::Slot, 0});
    s.installed[0] = false;
    CHECK(hit(l, s, 15, 15) == Hit{HitKind::Slot, 0});
}

TEST_CASE("refit slotAt reports disallowed slots for the hover label") {
    auto l = layout(427, 240);
    auto [x, y] = center(l.slots[3]);
    CHECK(slotAt(l, x, y) == 3);
    CHECK(slotAt(l, 0, 0) == -1);
}

TEST_CASE("refit rectangles use a half-open range") {
    Rect r{10, 10, 5, 5};
    CHECK(r.contains(10, 10));
    CHECK(r.contains(14.9f, 14.9f));
    CHECK_FALSE(r.contains(15, 12));
    CHECK_FALSE(r.contains(12, 15));
    CHECK_FALSE(r.contains(9.9f, 12));
}

TEST_CASE("refit slot label and tooltip anchors") {
    auto l = layout(427, 240);
    auto plain = labelAnchor(l, 0, false), loaded = labelAnchor(l, 0, true);
    CHECK(plain.x == l.slots[0].x + 9);
    CHECK(plain.y == l.slots[0].y + 20);
    CHECK(loaded.y == l.slots[0].y + 30);
    auto box = tooltipBox(100, 100, 40, 8, 427, 240);
    CHECK(box == Rect{112, 108, 48, 16});
    auto edge = tooltipBox(420, 235, 40, 8, 427, 240); // pushed back inside the window
    CHECK(edge.right() <= 427);
    CHECK(edge.bottom() <= 240);
    CHECK(edge.x >= 0);
    auto huge = tooltipBox(10, 10, 900, 8, 100, 50);
    CHECK(huge.x == 0);
}

TEST_CASE("refit frame and icon rectangles follow the Java insets") {
    Rect slot{100, 10, 18, 18};
    CHECK(slotFrameRect(slot, true, 1) == slot);
    CHECK(slotFrameRect(slot, false, 1) == Rect{101, 11, 16, 16});
    CHECK(slotItemRect(slot, 1) == Rect{101, 11, 16, 16});
    CHECK(slotTypeIconRect(slot, 1) == Rect{102, 12, 14, 14});
    CHECK(slotTypeIconRect({0, 0, 1, 1}, 1).w == 0); // never negative
    Rect pager{100, 40, 18, 8};
    CHECK(turnPageRect(pager, true, 1) == pager);
    CHECK(turnPageRect(pager, false, 1) == Rect{101, 41, 16, 6});
}

TEST_CASE("refit icon strip UVs cover all seven cells") {
    // gun::AttachmentTypes order: SCOPE MUZZLE STOCK GRIP LASER EXTENDED_MAG
    CHECK(iconCell(0, true) == 3);
    CHECK(iconCell(1, true) == 2);
    CHECK(iconCell(2, true) == 4);
    CHECK(iconCell(3, true) == 0);
    CHECK(iconCell(4, true) == 1);
    CHECK(iconCell(5, true) == 5);
    for (int i = 0; i < SlotCount; ++i) CHECK(iconCell(i, false) == IconNotAllowed);
    CHECK(iconCell(-1, true) == IconNotAllowed);
    CHECK(iconCell(SlotCount, true) == IconNotAllowed);
    std::array<bool, IconCells> seen{};
    for (int i = 0; i < SlotCount; ++i) seen[static_cast<size_t>(iconCell(i, true))] = true;
    seen[IconNotAllowed] = true;
    for (bool s : seen) CHECK(s);
    // pixel offsets of Java getSlotTextureXOffset in the 224 px wide strip
    for (int cell = 0; cell < IconCells; ++cell) {
        auto sprite = iconSprite(cell);
        CHECK(sprite.u * 224 == doctest::Approx(32.f * static_cast<float>(cell)));
        CHECK(sprite.du * 224 == doctest::Approx(32));
        CHECK(sprite.v == 0);
        CHECK(sprite.dv == 1);
    }
    CHECK(iconSprite(IconNotAllowed).u * 224 == doctest::Approx(192));
    CHECK(iconSprite(99) == iconSprite(IconNotAllowed));
    CHECK(iconSprite(-4) == iconSprite(0));
}

TEST_CASE("refit sprite UV rectangles match the Java blit calls") {
    CHECK(slotFrameSprite(true) == Sprite{0, 0, 1, 1});
    auto inner = slotFrameSprite(false);
    CHECK(inner.u * 18 == doctest::Approx(1));
    CHECK(inner.v * 18 == doctest::Approx(1));
    CHECK(inner.du * 18 == doctest::Approx(16));
    CHECK(inner.dv * 18 == doctest::Approx(16));

    auto hovered = unloadSprite(true), normal = unloadSprite(false); // 160x80: hovered u 0, normal u 80
    CHECK(hovered.u * 160 == 0);
    CHECK(normal.u * 160 == doctest::Approx(80));
    CHECK(hovered.du * 160 == doctest::Approx(80));
    CHECK(normal.du * 160 == doctest::Approx(80));
    CHECK(hovered.v == 0);
    CHECK(hovered.dv == 1);

    // 180x160 sheet: up at v 0, down at v 80
    auto upFull = turnPageSprite(true, true), downFull = turnPageSprite(false, true);
    CHECK(upFull.u == 0);
    CHECK(upFull.v == 0);
    CHECK(upFull.du == 1);
    CHECK(upFull.dv * 160 == doctest::Approx(80));
    CHECK(downFull.v * 160 == doctest::Approx(80));
    CHECK(downFull.dv * 160 == doctest::Approx(80));
    auto upInset = turnPageSprite(true, false), downInset = turnPageSprite(false, false);
    CHECK(upInset.u * 180 == doctest::Approx(10));
    CHECK(upInset.v * 160 == doctest::Approx(10));
    CHECK(upInset.du * 180 == doctest::Approx(160));
    CHECK(upInset.dv * 160 == doctest::Approx(60));
    CHECK(downInset.v * 160 == doctest::Approx(90));
    CHECK(downInset.dv * 160 == doctest::Approx(60));
}

TEST_CASE("refit installable filter") {
    CHECK(installable(entry(10, "SCOPE", 0, "a"), "SCOPE", 2));
    CHECK_FALSE(installable(entry(10, "MUZZLE", 0, "a"), "SCOPE", 2));
    CHECK_FALSE(installable(entry(10, "SCOPE", 0, "a", false), "SCOPE", 2));
    CHECK_FALSE(installable(entry(10, "SCOPE", 0, "a", true, 2), "SCOPE", 2));
    CHECK_FALSE(installable(entry(10, "SCOPE", 0, "a", true, 0), "SCOPE", 2));
    CHECK_FALSE(installable(entry(2, "SCOPE", 0, "a"), "SCOPE", 2)); // the gun's own slot
    CHECK_FALSE(installable(entry(-1, "SCOPE", 0, "a"), "SCOPE", 2));
    auto notAttachment = entry(10, "SCOPE", 0, "a");
    notAttachment.isAttachment = false;
    CHECK_FALSE(installable(notAttachment, "SCOPE", 2));
}

TEST_CASE("refit list is filtered and ordered by sort then name, stably") {
    std::vector<InventoryEntry> all{
        entry(5, "SCOPE", 2, "Beta"),
        entry(6, "SCOPE", 1, "Zulu"),
        entry(7, "MUZZLE", 0, "Ignored"),
        entry(8, "SCOPE", 1, "Alpha"),
        entry(9, "SCOPE", 1, "Alpha"), // equal key: stays after slot 8
        entry(10, "SCOPE", 0, "Locked", false),
        entry(11, "SCOPE", 0, "Stack", true, 3),
        entry(12, "SCOPE", 1, "Alpha"),
    };
    auto list = installableList(all, "SCOPE", 0);
    REQUIRE(list.size() == 5);
    CHECK(list[0].slot == 8);
    CHECK(list[1].slot == 9);
    CHECK(list[2].slot == 12);
    CHECK(list[3].slot == 6);
    CHECK(list[4].slot == 5);
    CHECK(installableList(all, "GRIP", 0).empty());
    CHECK(installableList({}, "SCOPE", 0).empty());
}

TEST_CASE("refit fitText truncates on code point boundaries") {
    auto narrow = [](std::string const& s) {
        float n = 0;
        for (unsigned char c : s) if ((c & 0xC0) != 0x80) n += 1;
        return n;
    };
    CHECK(fitText("short", 10, narrow) == "short");
    CHECK(fitText("abcdefghij", 8, narrow) == "abcde...");
    CHECK(fitText("abc", 2, narrow) == "");
    CHECK(fitText("abcdef", 3, narrow) == "...");
    auto cut = fitText("\xE6\x89\xA9\xE5\xAE\xB9\xE5\xBC\xB9\xE5\x8C\xA3\xE5\xAE\xB9\xE9\x87\x8F", 5, narrow); // 6 CJK characters
    CHECK(cut == "\xE6\x89\xA9\xE5\xAE\xB9...");
    CHECK(narrow(cut) == 5);
}

TEST_CASE("refit open decision order") {
    OpenInputs in;
    CHECK(openRefusal(in) == OpenRefusal::NoPlayer);
    in.player = true;
    CHECK(openRefusal(in) == OpenRefusal::NotHud);
    in.hud = true; in.spectator = true;
    CHECK(openRefusal(in) == OpenRefusal::Spectator);
    in.spectator = false;
    CHECK(openRefusal(in) == OpenRefusal::NoGun);
    in.gun = true; in.locked = true;
    CHECK(openRefusal(in) == OpenRefusal::Locked);
    in.locked = false; in.charging = true;
    CHECK(openRefusal(in) == OpenRefusal::Charging);
    in.charging = false;
    CHECK(openRefusal(in) == OpenRefusal::None);
    CHECK(std::string(openRefusalName(OpenRefusal::NoGun)) == "no-gun");
}

TEST_CASE("refit auto close decision") {
    CloseInputs in;
    in.openedSlot = in.slot = 3;
    CHECK(closeReason(in) == CloseReason::None);
    auto gone = in; gone.player = false;
    CHECK(closeReason(gone) == CloseReason::PlayerGone);
    auto dead = in; dead.alive = false;
    CHECK(closeReason(dead) == CloseReason::Dead);
    auto moved = in; moved.slot = 4;
    CHECK(closeReason(moved) == CloseReason::SlotChanged);
    auto swapped = in; swapped.sameGun = false;
    CHECK(closeReason(swapped) == CloseReason::GunChanged);
    auto empty = in; empty.gun = false;
    CHECK(closeReason(empty) == CloseReason::GunChanged);
    CHECK(std::string(closeReasonName(CloseReason::Dead)) == "dead");
}

TEST_CASE("Refit slot selection defaults to none, toggles off on re-click, and resets on disallowed slot") {
    CHECK(nextSlotSelection(-1, 0, true) == 0);
    CHECK(nextSlotSelection(0, 0, true) == -1);
    CHECK(nextSlotSelection(0, 2, true) == 2);
    CHECK(nextSlotSelection(0, 1, false) == -1);
    CHECK(nextSlotSelection(0, -1, true) == -1);
    CHECK(nextSlotSelection(0, SlotCount, true) == -1);

    auto l = layout(1280, 720);
    HitState s;
    s.allowed = {true, false, true, false, false, false};
    s.selected = -1;
    auto [s0x, s0y] = center(l.slots[0]);
    auto [s1x, s1y] = center(l.slots[1]);
    CHECK(hit(l, s, s0x, s0y).kind == HitKind::Slot);
    CHECK(hit(l, s, s0x, s0y).index == 0);
    CHECK(hit(l, s, s1x, s1y).kind == HitKind::None);
    CHECK(slotAt(l, s1x, s1y) == 1);
}

TEST_CASE("Built-in OEM attachments: parser, effective fallback, virtual filtering and builtin-first ordering") {
    auto const data = tacz::pack::parseGunData(tacz::pack::parseJsonText(R"({
        "bullet": { "damage": 6, "speed": 200 },
        "builtin_attachments": {
            "scope": {
                "attachments": ["tacz:scope_a", "tacz:scope_b"],
                "default_attached": "tacz:scope_a",
                "display_attachment": "tacz:scope_display",
                "show_icon": true
            },
            "muzzle": "tacz:muzzle_fixed",
            "stock": ["tacz:stock_a"]
        }
    })"));
    REQUIRE(data.builtInAttachments[0].has_value());
    CHECK(data.builtInAttachments[0]->defaultAttachment == tacz::pack::ResourceId{"tacz", "scope_a"});
    CHECK(data.builtInAttachments[0]->displayAttachment == tacz::pack::ResourceId{"tacz", "scope_display"});
    CHECK(data.builtInAttachments[0]->showIcon);
    CHECK(tacz::pack::isAllowedVirtualOem(data, {"tacz", "scope_a"}, 0));
    CHECK(tacz::pack::isAllowedVirtualOem(data, {"tacz", "scope_b"}, 0));
    CHECK_FALSE(tacz::pack::isAllowedVirtualOem(data, {"tacz", "other"}, 0));
    CHECK(tacz::pack::shouldShowVirtualOemIcon(data, {"tacz", "scope_a"}, 0));
    CHECK_FALSE(tacz::pack::shouldShowVirtualOemIcon(data, {"tacz", "scope_display"}, 0));

    REQUIRE(data.builtInAttachments[1].has_value());
    CHECK(data.builtInAttachments[1]->displayAttachment == tacz::pack::ResourceId{"tacz", "muzzle_fixed"});
    CHECK_FALSE(data.builtInAttachments[1]->showIcon);

    REQUIRE(data.builtInAttachments[2].has_value());
    CHECK_FALSE(data.builtInAttachments[2]->defaultAttachment.has_value());
    CHECK(tacz::pack::shouldShowVirtualOemIcon(data, {"tacz", "stock_a"}, 2));

    tacz::gun::InstalledAttachments raw{};
    auto const eff = tacz::pack::effectiveAttachments(data, raw);
    CHECK(eff[0] == "tacz:scope_display");
    CHECK(eff[1] == "tacz:muzzle_fixed");
    CHECK(eff[2].empty());

    raw[0] = "tacz:scope_custom";
    auto const effOverride = tacz::pack::effectiveAttachments(data, raw);
    CHECK(effOverride[0] == "tacz:scope_custom");
    CHECK(effOverride[1] == "tacz:muzzle_fixed");

    // Refit list: virtual OEM included without slot index; builtinOem entries sorted before regular ones.
    InventoryEntry regA = entry(1, "SCOPE", 1, "Alpha Scope");
    regA.id = "tacz:alpha";
    InventoryEntry regB = entry(2, "SCOPE", 10, "Beta Builtin Inventory");
    regB.id = "tacz:beta";
    regB.builtinOem = true;
    InventoryEntry virt;
    virt.slot = -1;
    virt.count = 1;
    virt.isAttachment = true;
    virt.type = "SCOPE";
    virt.allowed = true;
    virt.sort = 50;
    virt.virtualOem = true;
    virt.builtinOem = true;
    virt.id = "tacz:oem_scope";
    virt.name = "Zeta OEM";

    auto const sorted = installableList({regA, regB, virt}, "SCOPE", 0);
    REQUIRE(sorted.size() == 3);
    CHECK(sorted[0].id == "tacz:beta");
    CHECK(sorted[1].id == "tacz:oem_scope");
    CHECK(sorted[2].id == "tacz:alpha");

    // Virtual OEM unload succeeds without free inventory slots.
    tacz::gun::AttachmentExchangeInput unloadIn;
    unloadIn.inventorySize = 36;
    unloadIn.gunSlot = 0;
    unloadIn.isGun = true;
    unloadIn.typeAllowed = true;
    unloadIn.requestedType = "SCOPE";
    unloadIn.current.present = true;
    unloadIn.current.virtualMarked = true;
    unloadIn.freeSlots = 0;
    auto const dec = tacz::gun::decideAttachmentUnload(unloadIn);
    CHECK(dec.accepted());
    CHECK(dec.action == tacz::gun::AttachmentExchangeAction::ClearVirtual);
}
