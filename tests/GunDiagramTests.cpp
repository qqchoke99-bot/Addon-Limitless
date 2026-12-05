#include <doctest/doctest.h>
#include <limits>
#include "model/GunDiagram.h"
#include "pack/GunDiagramInputs.h"
#include "lua/ModifierScript.h"
#include <filesystem>

using namespace tacz::model::gundiagram;

namespace {
constexpr char Green[] = "\xC2\xA7" "a";
constexpr char Red[] = "\xC2\xA7" "c";
std::string withCode(std::string head, char const* code, std::string tail) { return head + " " + code + tail; }
Row find(Panel const& p, char const* key) {
    for (auto const& r : p.rows) if (r.titleKey == std::string(KeyPrefix) + key) return r;
    FAIL("missing row " << key);
    return {};
}
Inputs sample() {
    Inputs in;
    in.mode = Mode::Auto;
    in.ammoAmount = 30; in.maxAmmoCount = 30;
    in.sprintTime = .2f;
    auto same = [](float v) { return Stat{v, v}; };
    in.ads = same(.2f); in.ammoSpeed = same(300); in.armorIgnore = same(.5f); in.damage = same(20);
    in.effectiveRange = same(100); in.headShot = same(2); in.hipfire = same(2); in.sneak = same(1); in.lie = same(2.5f);
    in.aim = same(.1f); in.knockback = same(0); in.pierce = same(1); in.pitch = same(2); in.yaw = same(1);
    in.rpm = same(600); in.weight = same(3);
    return in;
}
}

TEST_CASE("diagram layout matches the Java absolute coordinates at full size") {
    auto shown = layout(1000, 600, 1000, false);
    REQUIRE(shown.visible);
    CHECK(shown.scale == 1.f);
    CHECK(HideY == 209);
    CHECK(shown.panel.x == 11); CHECK(shown.panel.y == 11); CHECK(shown.panel.w == 288); CHECK(shown.panel.h == 198);
    CHECK(shown.fireButton.x == 14); CHECK(shown.fireButton.y == 14); CHECK(shown.fireButton.w == 12); CHECK(shown.fireButton.h == 12);
    CHECK(shown.toggleButton.x == 11); CHECK(shown.toggleButton.y == 209); CHECK(shown.toggleButton.w == 288); CHECK(shown.toggleButton.h == 12);
    auto hidden = layout(1000, 600, 1000, true);
    CHECK(hidden.toggleButton.x == 11); CHECK(hidden.toggleButton.y == 11); CHECK(hidden.toggleButton.w == 288); CHECK(hidden.toggleButton.h == 16);
    CHECK(hidden.panel.w == 0); CHECK(hidden.fireButton.w == 0);
}

TEST_CASE("diagram shrinks on small windows and disappears below half scale") {
    auto narrow = layout(200, 600, 1000, false);
    REQUIRE(narrow.visible);
    CHECK(narrow.scale == doctest::Approx(200.f / 299.f));
    CHECK(layout(1000, 600, 150, false).visible == true);   // 150 / 299 is still above half scale
    CHECK(layout(1000, 600, 140, false).visible == false);  // the right limit counts like the window width
    CHECK(layout(1000, 600, 300, false).scale == 1.f);
    CHECK(layout(1000, 110, 1000, false).visible == false);
    CHECK(layout(1000, 221, 1000, false).scale == 1.f);
    CHECK(layout(1000, 150, 1000, false).scale == doctest::Approx(150.f / 221.f));
}

TEST_CASE("diagram hit testing: S button only while shown, toggle button always") {
    auto shown = layout(1000, 600, 1000, false);
    CHECK(hit(shown, 14, 14) == Target::FireSelect);
    CHECK(hit(shown, 25.5f, 25.5f) == Target::FireSelect);
    CHECK(hit(shown, 26, 14) == Target::None);
    CHECK(hit(shown, 13, 14) == Target::None);
    CHECK(hit(shown, 100, 100) == Target::None);  // inside the panel but on no button
    CHECK(hit(shown, 20, 215) == Target::Toggle);
    CHECK(hit(shown, 20, 221) == Target::None);
    auto hidden = layout(1000, 600, 1000, true);
    CHECK(hit(hidden, 14, 14) == Target::Toggle);  // the show button covers where S would be
    CHECK(hit(hidden, 20, 26) == Target::Toggle);  // the show button is 16 tall
    CHECK(hit(hidden, 20, 28) == Target::None);
    CHECK(hit(layout(100, 600, 100, false), 14, 14) == Target::None);
}

TEST_CASE("diagram text and bar positions follow the Java offsets") {
    auto l = layout(1000, 600, 1000, false);
    CHECK(nameX(l) == 16); CHECK(fireTextX(l) == 28); CHECK(valueX(l) == 221);
    CHECK(textY(l, 0) == 16); CHECK(textY(l, 1) == 26); CHECK(textY(l, 18) == 196);
    auto bar = barRect(l, 1, 0, 60);
    CHECK(bar.x == 94); CHECK(bar.y == 28); CHECK(bar.w == 60); CHECK(bar.h == 4);
    auto reversed = barRect(l, 1, 60, 0);
    CHECK(reversed.x == 94); CHECK(reversed.w == 60);
    CHECK(barRect(l, 0, 0, 500).w == 120);  // never past the 120 unit background
    auto half = layout(1000, 600, 1000, false);
    half.scale = .5f;
    CHECK(textY(half, 2) == 18);
    auto border = borderRects(Rect{10, 20, 30, 12});
    CHECK(border[0].x == 10); CHECK(border[0].y == 21); CHECK(border[0].h == 10);
    CHECK(border[2].x == 39);
    CHECK(border[3].y == 31);
}

TEST_CASE("String.format %.nf rounds half up on the shortest decimal expansion") {
    CHECK(fixed(2.675, 2) == "2.68");
    CHECK(fixed(1.005, 2) == "1.01");
    CHECK(fixed(0.125, 2) == "0.13");
    CHECK(fixed(0, 2) == "0.00");
    CHECK(fixed(-0.1f, 2) == "-0.10");
    CHECK(fixed(0.3f, 2) == "0.30");
    CHECK(fixed(99.95, 1) == "100.0");
    CHECK(fixed(1024, 1) == "1024.0");
    CHECK(fixed(0.004, 2) == "0.00");
    CHECK(fixed(12345.678, 0) == "12346");
    CHECK(fixed(std::numeric_limits<double>::infinity(), 2) == "Infinity");
    CHECK(fixed(-std::numeric_limits<double>::infinity(), 2) == "-Infinity");
    CHECK(fixed(std::nan(""), 2) == "NaN");
}

TEST_CASE("Java casts and Math.round") {
    CHECK(javaInt(2.9) == 2); CHECK(javaInt(-2.9) == -2);
    CHECK(javaInt(std::nan("")) == 0);
    CHECK(javaInt(1e20) == INT_MAX); CHECK(javaInt(-1e20) == INT_MIN);
    CHECK(javaRound(2.5) == 3); CHECK(javaRound(-2.5) == -2); CHECK(javaRound(-2.6) == -3);
    CHECK(javaRound(std::nan("")) == 0);
}

TEST_CASE("colour codes split a value text into green and red pieces") {
    auto parts = pieces(std::string("30 ") + Green + "(+10)");
    REQUIRE(parts.size() == 2);
    CHECK(parts[0].text == "30 "); CHECK(parts[0].tint == Tint::Normal);
    CHECK(parts[1].text == "(+10)"); CHECK(parts[1].tint == Tint::Green);
    auto red = pieces(std::string("a") + Red + "b" + "\xC2\xA7" "rc");
    REQUIRE(red.size() == 3);
    CHECK(red[1].tint == Tint::Red); CHECK(red[2].tint == Tint::Normal); CHECK(red[2].text == "c");
    CHECK(pieces("plain").size() == 1);
    CHECK(pieces("").empty());
}

TEST_CASE("panel has the Java line order: ammo, sprint, then the 16 modifier lines") {
    auto p = panel(sample());
    REQUIRE(p.rows.size() == 2 + ModifierLines);
    REQUIRE(Lines == 19);
    std::vector<std::string> expected{"ammo_capacity", "sprint_time", "ads", "ammo_speed", "armor_ignore", "damage",
        "effective_range", "head_shot", "hipfire_inaccuracy", "sneak_inaccuracy", "lie_inaccuracy", "aim_inaccuracy",
        "knockback", "pierce", "pitch", "yaw", "rpm", "weight"};
    REQUIRE(expected.size() == p.rows.size());
    for (size_t i = 0; i < expected.size(); ++i) CHECK(p.rows[i].titleKey == std::string(KeyPrefix) + expected[i]);
    CHECK(p.fireModeKey == std::string(KeyPrefix) + "auto");
}

TEST_CASE("fire mode names") {
    CHECK(modeKey(Mode::Auto) == std::string(KeyPrefix) + "auto");
    CHECK(modeKey(Mode::Semi) == std::string(KeyPrefix) + "semi");
    CHECK(modeKey(Mode::Burst) == std::string(KeyPrefix) + "burst");
    CHECK(modeKey(Mode::Unknown) == std::string(KeyPrefix) + "unknown");
}

TEST_CASE("unchanged stats show the plain value and a white bar only") {
    auto p = panel(sample());
    auto ads = find(p, "ads");
    CHECK(ads.value == "0.20s"); CHECK(ads.bar.base == 48); CHECK(ads.bar.from == ads.bar.to); CHECK(ads.bar.tint == Tint::Normal);
    CHECK(find(p, "damage").value == "20.00");
    CHECK(find(p, "rpm").value == "600rpm");
    CHECK(find(p, "ammo_speed").value == "600m/s");
    CHECK(find(p, "armor_ignore").value == "50.0%");
    CHECK(find(p, "effective_range").value == "100.0m");
    CHECK(find(p, "head_shot").value == "x2.00");
    CHECK(find(p, "knockback").value == "0.00");
    CHECK(find(p, "pierce").value == "1");
    CHECK(find(p, "weight").value == "3.00kg");
    CHECK(find(p, "aim_inaccuracy").value == "90.0%");
    CHECK(find(p, "sprint_time").value == "0.20s");
}

TEST_CASE("a slower aim time is red with a plus, a faster one is green") {
    auto in = sample();
    in.ads.modified = .3f;
    auto slower = find(panel(in), "ads");
    CHECK(slower.value == withCode("0.30s", Red, "(+0.10)"));
    CHECK(slower.bar.tint == Tint::Red); CHECK(slower.bar.base == 48); CHECK(slower.bar.from == 48); CHECK(slower.bar.to == 72);
    in.ads.modified = .1f;
    auto faster = find(panel(in), "ads");
    CHECK(faster.value == withCode("0.10s", Green, "(-0.10)"));
    CHECK(faster.bar.tint == Tint::Green); CHECK(faster.bar.from == 24); CHECK(faster.bar.to == 48);
}

TEST_CASE("damage rpm speed and pierce bars follow Java scales and rounding") {
    auto in = sample();
    in.damage.modified = 25; in.rpm.modified = 720; in.ammoSpeed.modified = 330; in.pierce.modified = 3;
    auto p = panel(in);
    auto damage = find(p, "damage");
    CHECK(damage.value == withCode("25.00", Green, "(+5.00)")); CHECK(damage.bar.base == 48); CHECK(damage.bar.to == 60);
    auto rpm = find(p, "rpm");
    CHECK(rpm.value == withCode("720rpm", Green, "(+120)")); CHECK(rpm.bar.base == 60); CHECK(rpm.bar.to == 72);
    auto speed = find(p, "ammo_speed");
    CHECK(speed.value == withCode("660m/s", Green, "(+60)")); CHECK(speed.bar.base == 60); CHECK(speed.bar.to == 66);
    auto pierce = find(p, "pierce");
    CHECK(pierce.value == withCode("3", Green, "(+2)")); CHECK(pierce.bar.base == 24); CHECK(pierce.bar.to == 72);
    in.damage.modified = 15; in.rpm.modified = 540;
    p = panel(in);
    auto lower = find(p, "damage");
    CHECK(lower.value == withCode("15.00", Red, "(-5.00)")); CHECK(lower.bar.tint == Tint::Red);
    CHECK(lower.bar.from == 36); CHECK(lower.bar.to == 48);
    CHECK(find(p, "rpm").value == withCode("540rpm", Red, "(-60)"));
}

TEST_CASE("a global bullet speed modifier scales the displayed speed and its bar") {
    auto in = sample();
    in.globalBulletSpeed = 1;
    in.ammoSpeed = {300, 360};
    auto speed = find(panel(in), "ammo_speed");
    CHECK(speed.value == withCode("360m/s", Green, "(+60)"));
    CHECK(speed.bar.base == 60); CHECK(speed.bar.to == 72);
}

TEST_CASE("armor ignore head shot knockback and range formats") {
    auto in = sample();
    in.armorIgnore.modified = .6f; in.headShot.modified = 2.5f; in.knockback = {0, .5f};
    in.effectiveRange.modified = 150;
    auto p = panel(in);
    CHECK(find(p, "armor_ignore").value == withCode("60.0%", Green, "(+10.0%)"));
    CHECK(find(p, "head_shot").value == withCode("x2.50", Green, "(+0.50)"));
    CHECK(find(p, "knockback").value == withCode("0.50", Green, "(+0.50)"));
    auto range = find(p, "effective_range");
    CHECK(range.value == withCode("150.0m", Green, "(+50.0)")); CHECK(range.bar.base == 120);
}

TEST_CASE("infinite effective range is capped at 1024 blocks on both sides") {
    auto in = sample();
    in.effectiveRange = {2147483647.f, 2147483647.f};
    auto range = find(panel(in), "effective_range");
    CHECK(range.value == "1024.0m"); CHECK(range.bar.base == 120);
    in.effectiveRange = {100, 2147483647.f};
    range = find(panel(in), "effective_range");
    CHECK(range.value == withCode("1024.0m", Green, "(+924.0)"));
}

TEST_CASE("inaccuracy lines are red when higher, aim is shown as accuracy") {
    auto in = sample();
    in.hipfire.modified = 1; in.sneak.modified = 1.5f; in.aim.modified = .05f;
    auto p = panel(in);
    auto hip = find(p, "hipfire_inaccuracy");
    CHECK(hip.value == withCode("1.00", Green, "(-1.00)")); CHECK(hip.bar.base == 24); CHECK(hip.bar.from == 12); CHECK(hip.bar.to == 24);
    auto sneak = find(p, "sneak_inaccuracy");
    CHECK(sneak.value == withCode("1.50", Red, "(+0.50)")); CHECK(sneak.bar.tint == Tint::Red);
    auto aim = find(p, "aim_inaccuracy");
    CHECK(aim.value == withCode("95.0%", Green, "(+5.0%)")); CHECK(aim.bar.base == 107);  // float 1 - 0.1 widened to double is 0.89999998, so (int) of 107.99999 is 107, as in Java CHECK(aim.bar.tint == Tint::Green);
    CHECK(find(p, "lie_inaccuracy").value == "2.50");
}

TEST_CASE("recoil and weight are red when higher") {
    auto in = sample();
    in.pitch.modified = 1.5f; in.yaw.modified = 1.25f; in.weight.modified = 3.5f;
    auto p = panel(in);
    CHECK(find(p, "pitch").value == withCode("1.50", Green, "(-0.50)"));
    CHECK(find(p, "yaw").value == withCode("1.25", Red, "(+0.25)"));
    CHECK(find(p, "weight").value == withCode("3.50kg", Red, "(+0.50)"));
}

TEST_CASE("ammo capacity: extended magazine adds green, inventory ammo prints INV") {
    auto in = sample();
    in.ammoAmount = 25; in.maxAmmoCount = 25;
    auto plain = panel(in).rows[0];
    CHECK(plain.value == "25"); CHECK(plain.bar.base == 30); CHECK(plain.bar.tint == Tint::Normal);
    in.maxAmmoCount = 40;
    auto extended = panel(in).rows[0];
    CHECK(extended.value == withCode("25", Green, "(+15)"));
    CHECK(extended.bar.base == 30); CHECK(extended.bar.from == 30); CHECK(extended.bar.to == 48); CHECK(extended.bar.tint == Tint::Green);
    in.ammoAmount = 90; in.maxAmmoCount = 200;
    auto capped = panel(in).rows[0];
    CHECK(capped.bar.base == 108); CHECK(capped.bar.to == 120);
    in.maxAmmoCount = 10;
    CHECK(panel(in).rows[0].value == "90");
    in.inventoryAmmo = true;
    auto inventory = panel(in).rows[0];
    CHECK(inventory.value == "INV"); CHECK(inventory.bar.base == 120);
}

TEST_CASE("sprint time bar is relative to half a second and clamped") {
    auto in = sample();
    in.sprintTime = .25f;
    CHECK(panel(in).rows[1].bar.base == 60);
    in.sprintTime = 2;
    CHECK(panel(in).rows[1].bar.base == 120);
    in.sprintTime = -1;
    CHECK(panel(in).rows[1].bar.base == 0);
}

TEST_CASE("bars never leave the 120 unit track") {
    Data d;
    d.defaultPercent = 2; d.modifierPercent = 3; d.modifier = 1; d.positivelyBetter = true;
    auto r = row(d);
    CHECK(r.bar.base == 120); CHECK(r.bar.to == 120);
    d.defaultPercent = -1; d.modifierPercent = -3; d.modifier = -1;
    r = row(d);
    CHECK(r.bar.base == 0); CHECK(r.bar.from == 0);
}

namespace {
class DiagramPack final : public tacz::pack::PackSource {
public:
    std::string label = "diagram";
    std::map<std::string, std::string> files;
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> out;
        for (auto const& [path, text] : files) if (path.starts_with(prefix)) out.push_back(path);
        return out;
    }
    std::optional<std::string> read(std::string_view path) const override {
        auto it = files.find(std::string(path));
        return it == files.end() ? std::nullopt : std::optional(it->second);
    }
};
tacz::pack::GunPackRegistry loadDefault() {
    tacz::pack::GunPackRegistry packs;
    std::vector<std::unique_ptr<tacz::pack::PackSource>> sources;
    sources.push_back(tacz::pack::openFolderPack(std::filesystem::path(TACZ_PROJECT_DIR) /
        "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun"));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    return packs;
}
[[maybe_unused]] bool const scriptsInstalled = (tacz::gun::modifierScriptEval() = &tacz::lua::evalModifierScript, true);
}

TEST_CASE("a bare gun's diagram inputs show no change on any line") {
    auto packs = loadDefault();
    auto gun = packs.gun({"tacz", "ak47"});
    REQUIRE(gun);
    tacz::gun::InstalledAttachments none{};
    auto in = tacz::pack::gunDiagramInputs(packs, gun->data, none, tacz::pack::FireMode::Auto, false);
    auto p = panel(in);
    REQUIRE(p.rows.size() == 18);
    for (size_t i = 2; i < p.rows.size(); ++i) {
        CAPTURE(p.rows[i].titleKey);
        CHECK(p.rows[i].bar.from == p.rows[i].bar.to);
        CHECK(p.rows[i].bar.tint == Tint::Normal);
        CHECK(p.rows[i].value.find("\xC2\xA7") == std::string::npos);
    }
    CHECK(in.mode == Mode::Auto);
    CHECK(in.ammoAmount == gun->data.ammoAmount);
    CHECK(in.rpm.base == static_cast<float>(tacz::gun::roundsPerMinute(gun->data, tacz::pack::FireMode::Auto)));
    CHECK(in.weight.base == gun->data.weight);
    CHECK(in.ads.base == gun->data.aimTime);
}

TEST_CASE("diagram inputs: extended magazine and chambered round change the ammo line only") {
    auto packs = loadDefault();
    auto gun = packs.gun({"tacz", "ak47"});
    REQUIRE(gun);
    tacz::gun::InstalledAttachments mag{};
    mag[5] = "tacz:extended_mag_1";
    auto in = tacz::pack::gunDiagramInputs(packs, gun->data, mag, tacz::pack::FireMode::Semi, false);
    CHECK(in.maxAmmoCount - in.ammoAmount == 4);
    CHECK(panel(in).rows[0].value == "30 " + std::string(GreenCode) + "(+4)");
    auto chambered = tacz::pack::gunDiagramInputs(packs, gun->data, mag, tacz::pack::FireMode::Semi, true);
    bool openBolt = gun->data.bolt == tacz::pack::Bolt::OpenBolt;
    CHECK(chambered.ammoAmount == gun->data.ammoAmount + (openBolt ? 0 : 1));
    CHECK(in.mode == Mode::Semi);
}

TEST_CASE("diagram inputs apply modifiers, scripts included, to the matching lines") {
    auto source = std::make_unique<DiagramPack>();
    source->files["gunpack.meta.json"] = R"({"namespace":"test","name":"Diagram","version":"1"})";
    source->files["data/test/index/attachments/grip.json"] = R"({"type":"grip","data":"test:grip"})";
    source->files["data/test/data/attachments/grip.json"] =
        R"({"ads":{"addend":0.1},"weight_modifier":{"addend":0.5},"rpm":{"percent":0.1},"pierce":{"addend":2},)"
        R"("damage":{"function":"y = x + 4"},"recoil":{"pitch":{"multiplier":0.5},"yaw":{"percent":-0.25}},)"
        R"("inaccuracy":{"addend":1},"aim_inaccuracy":{"multiplier":0.5}})";
    std::vector<std::unique_ptr<tacz::pack::PackSource>> sources;
    sources.push_back(std::move(source));
    tacz::pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    tacz::pack::GunData data;
    data.aimTime = .2f; data.weight = 3; data.rpm = 600; data.bullet.pierce = 1; data.bullet.damage = 10;
    data.recoil.pitch = {{0, {-2, 1}}}; data.recoil.yaw = {{0, {0.5f, -0.4f}}};
    data.inaccuracy = std::map<tacz::pack::InaccuracyType, float>{
        {tacz::pack::InaccuracyType::Stand, 2.f}, {tacz::pack::InaccuracyType::Aim, .1f}};
    tacz::gun::InstalledAttachments installed{};
    installed[3] = "test:grip";
    auto in = tacz::pack::gunDiagramInputs(packs, data, installed, tacz::pack::FireMode::Auto, false);
    CHECK(in.ads.modified == doctest::Approx(.3f));
    CHECK(in.weight.modified == doctest::Approx(3.5f));
    CHECK(in.rpm.base == 600); CHECK(in.rpm.modified == 660);
    CHECK(in.pierce.base == 1); CHECK(in.pierce.modified == 3);
    CHECK(in.damage.base == 10); CHECK(in.damage.modified == 14);
    CHECK(in.pitch.base == 2); CHECK(in.pitch.modified == doctest::Approx(1.f));
    CHECK(in.yaw.base == doctest::Approx(.5f)); CHECK(in.yaw.modified == doctest::Approx(.375f));
    CHECK(in.hipfire.base == 2); CHECK(in.hipfire.modified == 3);
    CHECK(in.aim.base == doctest::Approx(.1f)); CHECK(in.aim.modified == doctest::Approx(.05f));
    auto p = panel(in);
    CHECK(find(p, "damage").value == "14.00 " + std::string(GreenCode) + "(+4.00)");
    CHECK(find(p, "rpm").value == "660rpm " + std::string(GreenCode) + "(+60)");
    CHECK(find(p, "weight").value == "3.50kg " + std::string(RedCode) + "(+0.50)");
}

TEST_CASE("diagram inputs: burst shows the burst rate, unknown mode shows UNKNOWN, inventory feed shows INV") {
    tacz::pack::GunPackRegistry packs;
    tacz::pack::GunData data;
    data.rpm = 600; data.burst.bpm = 0;
    tacz::gun::InstalledAttachments none{};
    auto burst = tacz::pack::gunDiagramInputs(packs, data, none, tacz::pack::FireMode::Burst, false);
    CHECK(burst.rpm.base == 1); CHECK(burst.rpm.modified == 1);
    data.burst.bpm = 240;
    CHECK(tacz::pack::gunDiagramInputs(packs, data, none, tacz::pack::FireMode::Burst, false).rpm.base == 240);
    auto unknown = tacz::pack::gunDiagramInputs(packs, data, none, std::nullopt, false);
    CHECK(unknown.mode == Mode::Unknown);
    CHECK(panel(unknown).fireModeKey == std::string(KeyPrefix) + "unknown");
    data.reload.type = tacz::pack::FeedType::Inventory;
    CHECK(panel(tacz::pack::gunDiagramInputs(packs, data, none, std::nullopt, false)).rows[0].value == "INV");
}

TEST_CASE("diagram defaults to collapsed like Java HIDE_GUN_PROPERTY_DIAGRAMS") {
    CHECK(DefaultHidden == true);
    auto initial = layout(1000, 600, 1000, DefaultHidden);
    CHECK(initial.visible == true);
    CHECK(initial.hidden == true);
    CHECK(initial.panel.w == 0);
    CHECK(initial.fireButton.w == 0);
    CHECK(initial.toggleButton == Rect{11, 11, 288, 16});
}