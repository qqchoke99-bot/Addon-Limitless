#include <doctest/doctest.h>
#include <algorithm>
#include <cfloat>
#include <filesystem>
#include <limits>
#include <map>
#include "gun/ShootRules.h"
#include "gun/ShooterCooldowns.h"
#include "lua/ModifierScript.h"
#include "pack/AttachmentEffects.h"

using namespace tacz;

namespace {
[[maybe_unused]] bool const scriptsInstalled = (tacz::gun::modifierScriptEval() = &tacz::lua::evalModifierScript, true);

class GameplayPack final : public pack::PackSource {
public:
    std::string label = "gameplay";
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

struct Att { std::string name, type, json; };

pack::GunPackRegistry build(std::vector<Att> const& attachments) {
    auto source = std::make_unique<GameplayPack>();
    source->files["gunpack.meta.json"] = R"json({"namespace":"test","name":"Gameplay","version":"1"})json";
    for (auto const& a : attachments) {
        source->files["data/test/index/attachments/" + a.name + ".json"] =
            R"json({"type":")json" + a.type + R"json(","data":"test:)json" + a.name + R"json("})json";
        source->files["data/test/data/attachments/" + a.name + ".json"] = a.json;
    }
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(std::move(source));
    pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    return packs;
}

pack::GunPackRegistry const& attachments() {
    static auto const packs = build({
        {"fast", "grip", R"json({"rpm":{"addend":100}})json"},
        {"half", "grip", R"json({"rpm":{"addend":0.5}})json"},
        {"neg", "grip", R"json({"rpm":{"addend":-0.5}})json"},
        {"low", "grip", R"json({"rpm":{"addend":0.4}})json"},
        {"script", "grip", R"json({"rpm":{"function":"y = x + 50"}})json"},
        {"dmg", "grip", R"json({"damage":{"addend":2,"multiplier":2}})json"},
        {"range", "grip", R"json({"effective_range":{"addend":5}})json"},
        {"rpair", "grip", R"json({"damage":{"function":"y = r * 2"}})json"},
        {"headneg", "grip", R"json({"head_shot":{"addend":-5}})json"},
        {"headpos", "grip", R"json({"head_shot":{"addend":1}})json"},
        {"armorup", "grip", R"json({"armor_ignore":{"addend":0.5}})json"},
        {"armormax", "grip", R"json({"armor_ignore":{"addend":2}})json"},
        {"armormin", "grip", R"json({"armor_ignore":{"addend":-1}})json"},
        {"speed", "grip", R"json({"ammo_speed":{"addend":50}})json"},
        {"slow", "grip", R"json({"ammo_speed":{"addend":-500}})json"},
        {"pierce", "grip", R"json({"pierce":{"addend":1.5}})json"},
        {"pierceneg", "grip", R"json({"pierce":{"addend":-3}})json"},
        {"pierceround", "grip", R"json({"pierce":{"addend":0.4}})json"},
        {"kb", "grip", R"json({"knockback":{"addend":0.25}})json"},
        {"kbneg", "grip", R"json({"knockback":{"addend":-1}})json"},
        {"wmod", "grip", R"json({"weight_modifier":{"addend":1.5}})json"},
        {"wlegacy", "grip", R"json({"weight":2})json"},
        {"wboth", "grip", R"json({"weight_modifier":{"addend":1},"weight":2})json"},
        {"wpct", "grip", R"json({"weight_modifier":{"percent":-0.5}})json"},
        {"mv", "grip", R"json({"movement_speed":{"base":0.05,"aim":-0.5,"reload":0.25}})json"},
        {"mvempty", "grip", R"json({"movement_speed":{}})json"},
        {"stock_rpm", "stock", R"json({"rpm":{"addend":100}})json"},
        {"stock_script", "stock", R"json({"rpm":{"function":"y = x + 50"}})json"},
        {"stock_dmg", "stock", R"json({"damage":{"addend":1}})json"},
        {"stock_wlegacy", "stock", R"json({"weight":2})json"},
        {"stock_mv", "stock", R"json({"movement_speed":{"base":0.1}})json"},
        {"stock_plain", "stock", R"json({"ads":{"addend":0.1}})json"},
    });
    return packs;
}

gun::InstalledAttachments grip(char const* id) {
    gun::InstalledAttachments installed{};
    installed[3] = id;
    return installed;
}

pack::GunData baseGun() {
    pack::GunData data;
    data.rpm = 600;
    data.weight = 4;
    data.bullet.speed = 100;
    data.bullet.pierce = 1;
    data.bullet.knockback = .5f;
    data.bullet.extraDamage = pack::ExtraDamage{.25f, 2.f, {{10, 20}, {30, 15}, {60, 10}}};
    return data;
}

pack::GunData semiGun() {
    auto data = baseGun();
    auto& adjust = data.fireModeAdjust[pack::FireMode::Semi];
    adjust.damage = 5; adjust.rpm = 100; adjust.speed = 20; adjust.knockback = .25f;
    adjust.armorIgnore = .125f; adjust.headShotMultiplier = 1;
    return data;
}

pack::AttachmentShot shotOf(pack::GunData const& data, gun::InstalledAttachments const& installed,
    std::optional<pack::FireMode> mode = pack::FireMode::Auto, gun::DamageConfig const& config = {}) {
    return pack::attachmentShot(attachments(), data, installed, mode, config);
}

pack::GunPackRegistry loadDefault() {
    pack::GunPackRegistry packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_PROJECT_DIR) /
        "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun"));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    return packs;
}
}

TEST_CASE("Math.round semantics for modifier results that become ints") {
    CHECK(gun::roundToInt(2.5) == 3);
    CHECK(gun::roundToInt(-2.5) == -2);
    CHECK(gun::roundToInt(-2.6) == -3);
    CHECK(gun::roundToInt(0.49999999999999994) == 0);
    CHECK(gun::roundToInt(std::nan("")) == 0);
    CHECK(gun::roundToInt(4294967296.0 + 600) == 600);   // (int) of the long keeps the low 32 bits
    CHECK(gun::roundToInt(1e30) == -1);                  // Math.round saturates to Long.MAX_VALUE first
    CHECK(gun::roundToInt(-1e30) == 0);
}

TEST_CASE("attachment rpm applies the modifier, rounds half up and runs the function") {
    auto data = baseGun();
    gun::InstalledAttachments none{};
    auto rpm = [&](gun::InstalledAttachments const& installed, std::optional<pack::FireMode> mode = pack::FireMode::Auto) {
        return pack::attachmentRpm(attachments(), data, installed, mode);
    };
    CHECK(rpm(none) == 600);
    CHECK(rpm(grip("test:fast")) == 700);
    CHECK(rpm(grip("test:half")) == 601);   // 600.5 rounds up
    CHECK(rpm(grip("test:neg")) == 600);    // 599.5 rounds up
    CHECK(rpm(grip("test:low")) == 600);
    CHECK(rpm(grip("test:script")) == 650);
    auto both = grip("test:fast");
    both[2] = "test:stock_script";
    CHECK(rpm(both) == 750);                // (600 + 100), then the stock's function adds 50
    CHECK(rpm(grip("test:unknown")) == 600);
    data.exclusiveAttachments = {{"test:fast", {{"rpm", {{"addend", 1}}}}}};
    CHECK(rpm(grip("test:fast")) == 601);
}

TEST_CASE("attachment rpm starts from the rpm of the current fire mode") {
    auto data = semiGun();
    gun::InstalledAttachments none{};
    auto fast = grip("test:fast");
    auto script = grip("test:script");
    CHECK(pack::attachmentRpm(attachments(), data, none, pack::FireMode::Auto) == 600);
    CHECK(pack::attachmentRpm(attachments(), data, none, pack::FireMode::Semi) == 700);
    CHECK(pack::attachmentRpm(attachments(), data, none, std::nullopt) == 600);
    CHECK(pack::attachmentRpm(attachments(), data, fast, pack::FireMode::Semi) == 800);
    CHECK(pack::attachmentRpm(attachments(), data, script, pack::FireMode::Semi) == 750);
    data.rpm = 0;
    CHECK(pack::attachmentRpm(attachments(), data, none, pack::FireMode::Auto) == 300);
    CHECK(pack::attachmentRpm(attachments(), data, fast, pack::FireMode::Auto) == 400);
}

TEST_CASE("an attachment rpm overrides the pack rpm in every shoot interval and clamps to 1..1200") {
    auto data = baseGun();
    using M = pack::FireMode;
    CHECK(gun::shootIntervalMs(data, M::Auto) == 100);
    CHECK(gun::shootIntervalMs(data, M::Auto, 0, std::nullopt) == 100);
    CHECK(gun::shootIntervalMs(data, M::Auto, 0, 300) == 200);
    CHECK(gun::shootIntervalMs(data, M::Auto, 0, 1200) == 50);
    CHECK(gun::shootIntervalMs(data, M::Auto, 0, 5000) == 50);
    CHECK(gun::shootIntervalMs(data, M::Auto, 0, 0) == 60000);
    CHECK(gun::shootIntervalMs(data, M::Auto, 0, -50) == 60000);
    CHECK(gun::triggerIntervalMs(data, M::Semi, 0, 300) == 200);
    CHECK(gun::triggerIntervalMs(data, std::nullopt, 0, 300) == 200);
}

TEST_CASE("burst trigger interval ignores the attachment rpm") {
    auto data = baseGun();
    data.burst.minInterval = .5;
    CHECK(gun::triggerIntervalMs(data, pack::FireMode::Burst, 0, 1200) == 500);
    CHECK(gun::triggerIntervalMs(data, pack::FireMode::Burst, 0, 60) == 500);
    CHECK(gun::serverCooldownMs(data, pack::FireMode::Burst, 1000, 1000, 0, 1200) == 495);
    CHECK(gun::clientCooldownMs(data, pack::FireMode::Burst, 1000, 1000, 0, 1200) == 500);
}

TEST_CASE("server, client and synced cooldowns use the attachment rpm") {
    auto data = baseGun();
    using M = pack::FireMode;
    CHECK(gun::serverCooldownMs(data, M::Auto, 1000, 1000, 0, 300) == 195);
    CHECK(gun::clientCooldownMs(data, M::Auto, 1000, 1000, 0, 300) == 200);
    CHECK(gun::serverCooldownMs(data, M::Auto, 1000, 1000) == 95);
    CHECK(gun::serverCooldownMs(data, M::Auto, 1000, std::nullopt, 0, 300) == 0);
    CHECK(gun::clientCooldownMs(data, M::Auto, 1150, 1000, 0, 300) == 50);
    CHECK(gun::syncedShootCooldownMs(true, &data, M::Auto, 1000, {}, 1000, 0, 300) == 195);
    CHECK(gun::syncedShootCooldownMs(true, &data, M::Auto, 1500, 500, 1000, 0, 300) == 195);
    CHECK(gun::syncedShootCooldownMs(true, &data, M::Auto, 1000, {}, 1000) == 95);
    CHECK(gun::syncedShootCooldownMs(true, nullptr, M::Auto, 1000, {}, 1000, 0, 300) == -1);
    CHECK(gun::syncedShootCooldownMs(false, &data, M::Auto, 1000, {}, 1000, 0, 300) == 0);
}

TEST_CASE("heat still scales the attachment rpm after the clamp") {
    auto data = baseGun();
    data.heat = pack::GunHeatData{};
    data.heat->minRpmMod = data.heat->maxRpmMod = 2;
    using M = pack::FireMode;
    CHECK(gun::shootIntervalMs(data, M::Auto, 0) == 50);
    CHECK(gun::shootIntervalMs(data, M::Auto, 0, 600) == 50);
    CHECK(gun::shootIntervalMs(data, M::Auto, 0, 300) == 100);
    CHECK(gun::shootIntervalMs(data, M::Auto, 0, 1200) == 25);
    CHECK(gun::shootIntervalMs(data, M::Auto, 0, 5000) == 25);   // clamped to 1200 first, then doubled
    CHECK(gun::serverCooldownMs(data, M::Auto, 1000, 1000, 0, 1200) == 20);
    CHECK(gun::clientCooldownMs(data, M::Auto, 1000, 1000, 0, 1200) == 25);
}

TEST_CASE("without attachments the bullet takes exactly the old data values") {
    auto packs = loadDefault();
    REQUIRE_FALSE(packs.guns().empty());
    gun::InstalledAttachments none{};
    gun::DamageConfig config{1.5f, 1.25f, 0.5f};
    for (auto const& [id, entry] : packs.guns()) {
        auto const& data = entry.data;
        std::vector<std::optional<pack::FireMode>> modes = data.fireModes;
        modes.push_back(std::nullopt);
        for (auto mode : modes) {
            CAPTURE(id.toString());
            for (auto const& cfg : {gun::DamageConfig{}, config}) {
                auto shot = pack::attachmentShot(packs, data, none, mode, cfg);
                auto old = gun::BulletDamage::from(data, mode, cfg);
                REQUIRE(shot.damage.table.size() == old.table.size());
                for (size_t i = 0; i < old.table.size(); ++i) {
                    CHECK(shot.damage.table[i].distance == old.table[i].distance);
                    CHECK(shot.damage.table[i].damage == old.table[i].damage);
                }
                CHECK(shot.damage.effectiveRange == old.effectiveRange);
                CHECK(shot.damage.headShot == old.headShot);
                CHECK(shot.damage.armorIgnore == old.armorIgnore);
                CHECK(shot.damage.pelletModifier == old.pelletModifier);
            }
            auto shot = pack::attachmentShot(packs, data, none, mode);
            CHECK(shot.speedPerTick == gun::bulletSpeedPerTick(data, mode));
            CHECK(shot.pierce == std::max(data.bullet.pierce, 1));
            auto const* adjust = data.fireModeAdjustFor(mode);
            CHECK(shot.knockback == std::max(data.bullet.knockback + (adjust ? adjust->knockback : 0.f), 0.f));
            CHECK(pack::attachmentRpm(packs, data, none, mode) == gun::roundsPerMinute(data, mode));
            CHECK(gun::shootIntervalMs(data, mode, 0, pack::attachmentRpm(packs, data, none, mode))
                == gun::shootIntervalMs(data, mode));
        }
    }
}

TEST_CASE("every damage pair and the effective range are evaluated on their own") {
    auto data = baseGun();
    auto plain = shotOf(data, {});
    REQUIRE(plain.damage.table.size() == 3);
    CHECK(plain.damage.table[0].damage == 20);
    CHECK(plain.damage.effectiveRange == 10);

    auto boosted = shotOf(data, grip("test:dmg"));
    REQUIRE(boosted.damage.table.size() == 3);
    CHECK(boosted.damage.table[0].damage == 44);   // (20 + 2) * 2
    CHECK(boosted.damage.table[1].damage == 34);
    CHECK(boosted.damage.table[2].damage == 24);
    CHECK(boosted.damage.table[1].distance == 30);
    CHECK(boosted.damage.effectiveRange == 10);

    auto scripted = shotOf(data, grip("test:rpair"));   // r is each pair's own base
    CHECK(scripted.damage.table[0].damage == 40);
    CHECK(scripted.damage.table[1].damage == 30);
    CHECK(scripted.damage.table[2].damage == 20);

    auto stacked = grip("test:dmg");
    stacked[2] = "test:stock_dmg";
    CHECK(shotOf(data, stacked).damage.table[0].damage == 46);   // (20 + 2 + 1) * 2

    gun::DamageConfig config;
    config.damageBase = 2;
    CHECK(shotOf(data, grip("test:dmg"), pack::FireMode::Auto, config).damage.table[0].damage == 84);   // (40 + 2) * 2

    auto ranged = shotOf(data, grip("test:range"));
    CHECK(ranged.damage.effectiveRange == 15);
    CHECK(ranged.damage.atDistance(12) == 20);   // the first pair uses the effective range, not its own distance
    CHECK(ranged.damage.atDistance(16) == 15);
    CHECK(plain.damage.atDistance(12) == 15);

    data.bullet.extraDamage.reset();
    data.bullet.damage = 7;
    auto noTable = shotOf(data, grip("test:dmg"));
    REQUIRE(noTable.damage.table.size() == 1);
    CHECK(noTable.damage.table[0].damage == 18);   // (7 + 2) * 2
    CHECK(shotOf(data, {}).damage.effectiveRange == static_cast<float>(INT32_MAX));
    CHECK(shotOf(data, grip("test:range")).damage.effectiveRange == doctest::Approx(2147483647.0 + 5).epsilon(1e-6));
}

TEST_CASE("fire mode adjust is part of the base each modifier starts from") {
    auto data = semiGun();
    auto semi = shotOf(data, grip("test:dmg"), pack::FireMode::Semi);
    CHECK(semi.damage.table[0].damage == 54);   // (20 + 5 + 2) * 2
    CHECK(semi.damage.table[2].damage == 34);
    auto auto_ = shotOf(data, grip("test:dmg"), pack::FireMode::Auto);
    CHECK(auto_.damage.table[0].damage == 44);
    CHECK(shotOf(data, grip("test:speed"), pack::FireMode::Semi).speedPerTick == doctest::Approx(17));   // (100 + 20 + 50) * 2 / 20
    CHECK(shotOf(data, grip("test:kb"), pack::FireMode::Semi).knockback == doctest::Approx(1.0));          // .5 + .25 + .25
    CHECK(shotOf(data, {}, pack::FireMode::Semi).knockback == doctest::Approx(.75));
    CHECK(shotOf(data, {}, pack::FireMode::Semi).damage.armorIgnore == doctest::Approx(.375));
    CHECK(shotOf(data, {}, pack::FireMode::Semi).damage.headShot == doctest::Approx(3));
}

TEST_CASE("head shot is floored at 0 and armor ignore is clamped to 0..1 after the modifiers") {
    auto data = baseGun();
    CHECK(shotOf(data, {}).damage.headShot == 2);
    CHECK(shotOf(data, grip("test:headpos")).damage.headShot == 3);
    CHECK(shotOf(data, grip("test:headneg")).damage.headShot == 0);   // 2 - 5 = -3
    gun::DamageConfig config;
    config.headShotBase = 2;
    CHECK(shotOf(data, grip("test:headpos"), pack::FireMode::Auto, config).damage.headShot == 5);   // 2 * 2 + 1
    CHECK(shotOf(data, {}).damage.armorIgnore == .25f);
    CHECK(shotOf(data, grip("test:armorup")).damage.armorIgnore == .75f);
    CHECK(shotOf(data, grip("test:armormax")).damage.armorIgnore == 1);
    CHECK(shotOf(data, grip("test:armormin")).damage.armorIgnore == 0);
    config.armorIgnoreBase = 2;
    CHECK(shotOf(data, {}, pack::FireMode::Auto, config).damage.armorIgnore == .5f);
    CHECK(shotOf(data, grip("test:armormin"), pack::FireMode::Auto, config).damage.armorIgnore == 0);
}

TEST_CASE("bullet speed applies the modifier before the global multiplier") {
    auto data = baseGun();
    CHECK(shotOf(data, {}).speedPerTick == doctest::Approx(10));
    CHECK(shotOf(data, grip("test:speed")).speedPerTick == doctest::Approx(15));   // (100 + 50) * 2 / 20
    CHECK(shotOf(data, grip("test:slow")).speedPerTick == 0);                       // never negative
}

TEST_CASE("pierce is rounded like Math.round and is at least 1") {
    auto data = baseGun();
    CHECK(shotOf(data, {}).pierce == 1);
    CHECK(shotOf(data, grip("test:pierce")).pierce == 3);        // 1 + 1.5 = 2.5
    CHECK(shotOf(data, grip("test:pierceround")).pierce == 1);   // 1.4
    CHECK(shotOf(data, grip("test:pierceneg")).pierce == 1);     // -2
    data.bullet.pierce = 0;
    CHECK(shotOf(data, {}).pierce == 1);
    data.bullet.pierce = 4;
    CHECK(shotOf(data, grip("test:pierce")).pierce == 6);        // 5.5
    CHECK(shotOf(data, grip("test:pierceneg")).pierce == 1);
}

TEST_CASE("knockback is floored at 0") {
    auto data = baseGun();
    CHECK(shotOf(data, {}).knockback == .5f);
    CHECK(shotOf(data, grip("test:kb")).knockback == .75f);
    CHECK(shotOf(data, grip("test:kbneg")).knockback == 0);
    data.bullet.knockback = -2;
    CHECK(shotOf(data, {}).knockback == 0);
}

TEST_CASE("movement speed is left alone unless an installed attachment has movement_speed") {
    auto data = baseGun();
    data.movementSpeed = {.1f, .1f, -.1f};
    auto speed = [&](gun::InstalledAttachments const& installed) { return pack::attachmentMoveSpeed(attachments(), data, installed); };
    auto untouched = speed({});
    CHECK(untouched.base == .1f); CHECK(untouched.aim == .1f); CHECK(untouched.reload == -.1f);
    auto rpmOnly = speed(grip("test:fast"));
    CHECK(rpmOnly.base == .1f); CHECK(rpmOnly.aim == .1f); CHECK(rpmOnly.reload == -.1f);
    auto plainStock = grip("test:fast");
    plainStock[2] = "test:stock_plain";
    auto plain = speed(plainStock);
    CHECK(plain.reload == -.1f);

    auto moved = speed(grip("test:mv"));
    CHECK(moved.base == doctest::Approx(.15));
    CHECK(moved.aim == 0);                          // .1 - .5 floors at 0
    CHECK(moved.reload == doctest::Approx(.15));    // -.1 + .25

    auto empty = speed(grip("test:mvempty"));       // an empty object still counts, and floors the negative value
    CHECK(empty.base == .1f); CHECK(empty.aim == .1f); CHECK(empty.reload == 0);

    auto stacked = grip("test:mv");
    stacked[2] = "test:stock_mv";
    CHECK(speed(stacked).base == doctest::Approx(.25));
    CHECK(speed(stacked).aim == 0);

    data.movementSpeed = {};
    CHECK(speed(grip("test:mv")).aim == 0);
    CHECK(speed(grip("test:mv")).base == doctest::Approx(.05));
}

TEST_CASE("weight takes weight_modifier, falls back to the deprecated weight and sums over slots") {
    auto data = baseGun();
    CHECK(pack::attachmentWeight(attachments(), data, {}) == 4);
    CHECK(pack::attachmentWeight(attachments(), data, grip("test:fast")) == 4);
    CHECK(pack::attachmentWeight(attachments(), data, grip("test:wmod")) == 5.5f);
    CHECK(pack::attachmentWeight(attachments(), data, grip("test:wlegacy")) == 6);
    CHECK(pack::attachmentWeight(attachments(), data, grip("test:wboth")) == 5);   // the modern object wins
    CHECK(pack::attachmentWeight(attachments(), data, grip("test:wpct")) == 2);
    auto stacked = grip("test:wmod");
    stacked[2] = "test:stock_wlegacy";
    CHECK(pack::attachmentWeight(attachments(), data, stacked) == 7.5f);
    data.weight = 0;
    CHECK(pack::attachmentWeight(attachments(), data, {}) == 0);
}
