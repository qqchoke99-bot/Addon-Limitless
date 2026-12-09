#include <doctest/doctest.h>

#include "gun/MeleeProtocol.h"
#include "gun/UnloadKey.h"
#include "model/AmmoBox.h"
#include "model/BulletHole.h"
#include "model/GunHud.h"
#include "model/SettingsLayout.h"
#include "model/TaczConfig.h"
#include "pack/GunDiagramInputs.h"
#include "pack/GunPackParser.h"
#include "sound/SoundConcurrency.h"

namespace {
using namespace tacz::model::config;
} // namespace

TEST_CASE("TaczConfig client and server configs round-trip and clamp") {
    ClientConfig cc;
    cc.holdToAim = false;
    cc.openConfigKey = "Ctrl+Alt+T";
    cc.crosshairType = "CROSS_2";
    cc.hitMarketStartPosition = 9999.0;
    cc.screenDistanceCoefficient = -5.0;
    cc.hitSoundConcurrencyLimit = -1;
    cc.clamp();
    CHECK(cc.hitMarketStartPosition == doctest::Approx(1024.0));
    CHECK(cc.screenDistanceCoefficient == doctest::Approx(0.0));
    CHECK(cc.hitSoundConcurrencyLimit == 0);
    CHECK(cc.crosshairType == "cross_2");

    auto decodedClient = decodeClientConfig(encodeJson(cc));
    REQUIRE(decodedClient.has_value());
    CHECK(*decodedClient == cc);

    ServerGameplayConfig sc;
    sc.defaultGunFireSoundDistance = 96;
    sc.enableGunSoundAnger = false;
    sc.ammoBoxStackSize = 999;
    sc.crawlMaxUpAngle = 120.0;
    sc.clamp();
    CHECK(sc.ammoBoxStackSize == 64);
    CHECK(sc.crawlMaxUpAngle == doctest::Approx(90.0));

    auto decodedServer = decodeServerConfig(encodeJson(sc));
    REQUIRE(decodedServer.has_value());
    CHECK(*decodedServer == sc);
}

TEST_CASE("TaczConfig legacy migration overlays old config files accurately") {
    ClientConfig cc;
    mergeLegacyAimJson(cc, {{"hold_to_aim", false}, {"unloadKey", "Shift+R"}, {"screen_distance_coefficient", 1.5}});
    mergeLegacyRenderJson(cc, {{"bullet_hole_particle_life", 120}, {"ocular_inflate", 0.002}});
    mergeLegacyHudJson(cc, {{"crosshair_type", "circle_3"}, {"kill_amount_enable", false}});
    CHECK_FALSE(cc.holdToAim);
    CHECK(cc.unloadKey == "Shift+R");
    CHECK(cc.screenDistanceCoefficient == doctest::Approx(1.5));
    CHECK(cc.bulletHoleParticleLife == 120);
    CHECK(cc.ocularInflate == doctest::Approx(0.002));
    CHECK(cc.crosshairType == "circle_3");
    CHECK_FALSE(cc.killAmountEnable);

    ServerGameplayConfig sc;
    mergeLegacyCrawlServerJson(sc, {{"enableCrawl", false}, {"enableCrawlWithoutGun", false}});
    mergeLegacyWorkbenchJson(sc, {{"enable_table_filter", false}});
    mergeLegacyServerConfigJson(sc, {{"server_shoot_network_check", false}, {"server_shoot_cooldown_check", false}});
    CHECK_FALSE(sc.enableCrawl);
    CHECK_FALSE(sc.enableCrawlWithoutGun);
    CHECK_FALSE(sc.enableDefaultGunSmithTableFilter);
    CHECK_FALSE(sc.serverShootNetworkCheck);
    CHECK_FALSE(sc.serverShootCooldownCheck);
}

TEST_CASE("UnloadKey parses named keys and preserves strict modifier casing") {
    auto tab = tacz::gun::unload::parseKey("Tab");
    REQUIRE(tab);
    CHECK(tab->key == 0x09);
    CHECK(tab->text() == "Tab");

    auto altT = tacz::gun::unload::parseKey("Alt+T");
    REQUIRE(altT);
    CHECK(altT->key == 'T');
    CHECK(altT->modifiers == tacz::gun::unload::Alt);
    CHECK(altT->text() == "Alt+T");

    auto semi = tacz::gun::unload::parseKey("VK_186");
    REQUIRE(semi);
    CHECK(semi->text() == "Semicolon");

    CHECK_FALSE(tacz::gun::unload::parseKey("ctrl+R").has_value());
    CHECK_FALSE(tacz::gun::unload::parseKey("Alt+r").has_value());
}

TEST_CASE("Sound muting, BulletHole 128m maxDistance, HitMarker startPosition, AmmoBox stackSize") {
    auto disp = tacz::pack::parseGunDisplay(nlohmann::json{
        {"sounds", {{"fire_select", ""}, {"reload_tactical", nullptr}, {"shoot", "tacz:ak47/shoot"}}}
    });
    CHECK(disp.mutedSounds.contains("fire_select"));
    CHECK(disp.mutedSounds.contains("reload_tactical"));
    CHECK_FALSE(disp.sounds.contains("fire_select"));
    CHECK(disp.sounds.contains("shoot"));

    tacz::model::hole::Message msg;
    msg.dimension = 0;
    msg.hit = {0.5, 64.5, 0.5};
    CHECK(tacz::model::hole::recipient(0, {100, 64, 0}, msg, 128.0));
    CHECK_FALSE(tacz::model::hole::recipient(0, {100, 64, 0}, msg));

    tacz::model::hud::HitMarker marker;
    marker.mark(1000, true, false);
    auto frame = marker.sample(1000, 12.0f);
    CHECK(frame.offset == doctest::Approx(12.0f));

    CHECK(tacz::model::ammobox::maxCapacity(60, 0, 5) == 300);
    CHECK(tacz::model::ammobox::maxCapacity(60, 2, 5) == 900);
}

TEST_CASE("SettingsLayout geometry, TextEdit, NumberInput, and ScrollBar match Lamium rules") {
    using namespace tacz::model::settings_ui;

    CHECK(SettingsTableLayout::scaleFor(640.f, 400.f, 10) == doctest::Approx(1.0f));
    float const shrunk = SettingsTableLayout::scaleFor(320.f, 240.f, 10);
    CHECK(shrunk > 0.f);
    CHECK(shrunk < 1.0f);

    auto const t = SettingsTableLayout::fit(640.f, 400.f, 40, 2, 10);
    REQUIRE(t.usable());
    CHECK(t.width == doctest::Approx(624.f));
    CHECK(t.height == doctest::Approx(380.f));
    CHECK(t.first == 2);
    CHECK(t.visible > 15);
    CHECK(t.keyX > t.stateX);

    auto const hitRow = t.hit(t.stateX + 2.f, t.rowsTop + 3.f, 10);
    CHECK(hitRow.zone == SettingsTableLayout::Zone::Row);
    CHECK(hitRow.index == 2);
    CHECK(hitRow.column == SettingsTableLayout::Column::State);

    auto const hitPinned = t.hit(t.left + 10.f, t.pinnedItemY(1) + 2.f, 10);
    CHECK(hitPinned.zone == SettingsTableLayout::Zone::Nav);
    CHECK(hitPinned.index == 9);

    auto const hitClose = t.hit(t.closeX + 5.f, t.top + 6.f, 10);
    CHECK(hitClose.zone == SettingsTableLayout::Zone::Close);

    CHECK(t.sliderFraction(t.sliderX()) == doctest::Approx(0.0f));
    CHECK(t.sliderFraction(t.sliderValueX() + 10.f) < 0.0f);
    CHECK(SettingsTableLayout::sliderValue(0.5f, 0.0, 10.0, 0.5) == doctest::Approx(5.0));

    CHECK(t.stepperPart(t.stepperX() + 2.f) == -1);
    CHECK(t.stepperPart(t.stepperX() + t.stepperWidth() - 2.f) == 1);
    CHECK(t.stepperPart(t.stepperX() + 30.f) == 0);
    CHECK(t.stepperPart(t.left) == 2);

    ScrollBar sb = t.listBar();
    CHECK(sb.scrolls());
    CHECK(sb.hit(sb.x, sb.top + 5.f));
    CHECK(SettingsTableLayout::reveal(10, 5, 10) == 5);
    CHECK(SettingsTableLayout::reveal(0, 15, 10) == 6);

    TextEdit edit;
    CHECK(edit.type("abc中文"));
    CHECK(edit.value() == "abc中文");
    CHECK(edit.type("d\be"));
    CHECK(edit.value() == "abc中文e");
    CHECK(edit.backspace());
    CHECK(edit.value() == "abc中文");
    CHECK(edit.backspace());
    CHECK(edit.value() == "abc中");
    edit.left(false);
    CHECK(edit.erase());
    CHECK(edit.value() == "abc");
    edit.selectAll();
    CHECK(edit.type("new"));
    CHECK(edit.value() == "new");

    auto const t12 = SettingsTableLayout::fit(640.f, 400.f, 40, 2, 12);
    REQUIRE(t12.usable());
    auto const hitPinned12 = t12.hit(t12.left + 10.f, t12.pinnedItemY(1) + 2.f, 12);
    CHECK(hitPinned12.zone == SettingsTableLayout::Zone::Nav);
    CHECK(hitPinned12.index == 11);

    NumberInput num;
    num.begin(1.33, 2, false);
    CHECK(num.value() == "1.33");
    CHECK(num.parsed(0.1, 3.0) == doctest::Approx(1.33));
    CHECK(num.typeNumeric("9.9", false));
    CHECK_FALSE(num.parsed(0.1, 3.0).has_value());
    CHECK(num.committed(0.1, 3.0) == doctest::Approx(3.0));
    num.restore();
    CHECK(num.value() == "1.33");
}

TEST_CASE("UTF-8/UTF-16 IME cursor and truncation helpers handle ASCII, CJK, and emoji cleanly") {
    using namespace tacz::model::settings_ui::utf8;

    CHECK(utf16Length("") == 0);
    CHECK(utf16Length("设置") == 2);
    CHECK(utf16Length("fov设置abc") == 8);
    std::string const emoji = "\xF0\x9F\x8E\xAF"; // U+1F3AF (4 UTF-8 bytes = 2 UTF-16 code units)
    std::string const mixed = "a" + emoji + "设";
    CHECK(utf16Length(mixed) == 4);

    CHECK(byteOffsetForUtf16Index(mixed, -5) == 0);
    CHECK(byteOffsetForUtf16Index(mixed, 0) == 0);
    CHECK(byteOffsetForUtf16Index(mixed, 1) == 1);
    CHECK(byteOffsetForUtf16Index(mixed, 2) == 1); // lands inside surrogate pair -> stops cleanly at boundary
    CHECK(byteOffsetForUtf16Index(mixed, 3) == 5);
    CHECK(byteOffsetForUtf16Index(mixed, 4) == mixed.size());
    CHECK(byteOffsetForUtf16Index(mixed, 999) == mixed.size());

    std::string const zhMix = "fov设置abc";
    CHECK(byteOffsetForUtf16Index(zhMix, 3) == 3);
    CHECK(byteOffsetForUtf16Index(zhMix, 4) == 6);
    CHECK(byteOffsetForUtf16Index(zhMix, 5) == 9);
    CHECK(byteOffsetForUtf16Index(zhMix, 8) == zhMix.size());

    CHECK(sanitizeAndTruncate("a\x01\x08\x7F设置b", 16) == "a设置b");
    CHECK(sanitizeAndTruncate("设置abc", 4) == "设");
    CHECK(sanitizeAndTruncate("设置abc", 2).empty());
    CHECK(sanitizeAndTruncate("abc", 3) == "abc");
}

TEST_CASE("Optional Disabled keys, configurable melee bind, target sound gain, and diagram multipliers work") {
    ClientConfig cc;
    cc.meleeKey    = "disabled";
    cc.interactKey = "Disabled";
    cc.crawlKey    = "DISABLED";
    cc.reloadKey   = "Disabled";
    cc.clamp();
    CHECK(cc.meleeKey == "Disabled");
    CHECK(cc.interactKey == "Disabled");
    CHECK(cc.crawlKey == "Disabled");
    CHECK(cc.reloadKey == "R");

    auto meleeG = tacz::gun::melee::parseConfigurableBinding("G");
    auto meleeH = tacz::gun::melee::parseConfigurableBinding("Ctrl+H");
    auto meleeR = tacz::gun::melee::parseConfigurableBinding("R");
    auto meleeV = tacz::gun::melee::parseConfigurableBinding("Alt+V");
    auto meleeOff = tacz::gun::melee::parseConfigurableBinding("Disabled");
    REQUIRE(meleeG.has_value());
    CHECK(meleeG->enabled);
    CHECK(meleeG->matches('G', 0));
    REQUIRE(meleeH.has_value());
    CHECK(meleeH->matches('H', tacz::gun::unload::Ctrl));
    REQUIRE(meleeR.has_value());
    CHECK(meleeR->matches('R', 0));
    REQUIRE(meleeV.has_value());
    CHECK(meleeV->matches('V', tacz::gun::unload::Alt));
    REQUIRE(meleeOff.has_value());
    CHECK_FALSE(meleeOff->enabled);

    using tacz::sound::targetHitLinearGain;
    CHECK(targetHitLinearGain(0.0, 128) == doctest::Approx(1.0f));
    CHECK(targetHitLinearGain(64.0, 128) == doctest::Approx(0.5f));
    CHECK(targetHitLinearGain(128.0, 128) == doctest::Approx(0.0f));
    CHECK(targetHitLinearGain(0.0, 8) == doctest::Approx(0.5f));
    CHECK(targetHitLinearGain(8.0, 8) == doctest::Approx(0.25f));
    CHECK(targetHitLinearGain(16.0, 8) == doctest::Approx(0.0f));
    CHECK(targetHitLinearGain(128.0, 256) == doctest::Approx(0.5f));
    CHECK(targetHitLinearGain(256.0, 256) == doctest::Approx(0.0f));

    tacz::pack::GunPackRegistry packs;
    tacz::pack::GunData         gun;
    gun.bullet.damage = 10.0f;
    tacz::pack::ExtraDamage extra;
    extra.armorIgnore        = 0.25f;
    extra.headShotMultiplier = 1.5f;
    gun.bullet.extraDamage   = extra;
    auto in = tacz::pack::gunDiagramInputs(
        packs, gun, {}, tacz::pack::FireMode::Auto, false, 4.0f, 1.5f, 2.0f, 1.2f
    );
    CHECK(in.globalBulletSpeed == doctest::Approx(4.0f));
    CHECK(in.damage.base == doctest::Approx(15.0f));
    CHECK(in.armorIgnore.base == doctest::Approx(0.5f));
    CHECK(in.headShot.base == doctest::Approx(1.8f));
}

TEST_CASE("P1 server list fields, crawl without gun default, and legacy interact migration work") {
    ServerGameplayConfig srv;
    CHECK(srv.enableCrawlWithoutGun);
    CHECK(srv.destroyBlocks == std::vector<std::string>{"#forge:glass", "#forge:glass_panes"});
    CHECK(srv.bulletDamageIgnoreList
          == std::vector<std::string>{"minecraft:painting", "minecraft:item_frame", "minecraft:glow_item_frame"});

    srv.passThroughBlocks = {"  minecraft:vine ", "", "minecraft:vine", "#minecraft:leaves"};
    srv.destroyBlocks     = {"#forge:glass", "minecraft:tinted_glass"};
    srv.bulletDamageIgnoreList = {"minecraft:painting"};
    srv.interactKeyWhitelistBlocks = {"minecraft:anvil"};
    srv.interactKeyBlacklistBlocks = {"minecraft:chest"};
    srv.interactKeyWhitelistEntities = {"#family:villager"};
    srv.interactKeyBlacklistEntities = {"minecraft:horse"};
    srv.gunPegboardWhitelistItems = {"#minecraft:swords"};
    srv.gunPegboardBlacklistItems = {"minecraft:wooden_sword"};
    srv.clamp();
    CHECK(srv.passThroughBlocks == std::vector<std::string>{"minecraft:vine", "#minecraft:leaves"});

    auto decoded = decodeServerConfig(encodeJson(srv));
    REQUIRE(decoded.has_value());
    CHECK(decoded->passThroughBlocks == srv.passThroughBlocks);
    CHECK(decoded->destroyBlocks == srv.destroyBlocks);
    CHECK(decoded->bulletDamageIgnoreList == srv.bulletDamageIgnoreList);
    CHECK(decoded->interactKeyWhitelistBlocks == srv.interactKeyWhitelistBlocks);
    CHECK(decoded->interactKeyBlacklistBlocks == srv.interactKeyBlacklistBlocks);
    CHECK(decoded->interactKeyWhitelistEntities == srv.interactKeyWhitelistEntities);
    CHECK(decoded->interactKeyBlacklistEntities == srv.interactKeyBlacklistEntities);
    CHECK(decoded->gunPegboardWhitelistItems == srv.gunPegboardWhitelistItems);
    CHECK(decoded->gunPegboardBlacklistItems == srv.gunPegboardBlacklistItems);

    nlohmann::json const legacy = {
        {"interact_key_whitelist_blocks", {"mod:btn"}},
        {"interact_key_blacklist_entities", {"minecraft:villager"}}
    };
    ServerGameplayConfig migratedTarget;
    mergeLegacyClientInteractLists(migratedTarget, legacy);
    CHECK(migratedTarget.interactKeyWhitelistBlocks == std::vector<std::string>{"mod:btn"});
    CHECK(migratedTarget.interactKeyBlacklistEntities == std::vector<std::string>{"minecraft:villager"});
}
