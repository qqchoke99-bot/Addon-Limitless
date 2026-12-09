#include <ostream>
#include <doctest/doctest.h>
#include "gun/CrawlIntent.h"
#include "gun/CrawlObservability.h"
#include <string_view>
namespace c=tacz::gun::crawlintent;

TEST_CASE("crawl intent override enters holds and releases cleanly") {
    c::State s; c::Checks checks;
    CHECK(std::string_view(s.accept(true,1,100))=="none");
    CHECK(s.step(checks));
    CHECK(s.ownedIntent);
    CHECK(s.step(checks));
    CHECK(std::string_view(s.accept(false,2,101))=="none");
    CHECK_FALSE(s.step(checks));
    CHECK_FALSE(s.ownedIntent);
    CHECK_FALSE(s.step(checks));
}

TEST_CASE("crawl intent rejects sequence replay and reordering") {
    c::State s;
    CHECK(std::string_view(s.accept(true,0,0))=="sequence");
    CHECK(std::string_view(s.accept(true,5,0))=="none");
    CHECK(std::string_view(s.accept(false,4,0))=="sequence");
    CHECK(std::string_view(s.accept(false,5,0))=="sequence");
    CHECK(s.desired);
    CHECK(std::string_view(s.accept(false,6,0))=="none");
    CHECK_FALSE(s.desired);
}

TEST_CASE("crawl intent ten tick cooldown never delays exit") {
    c::State s;
    s.accept(true,1,10); s.accept(false,2,10);
    CHECK(std::string_view(s.accept(true,3,19))=="cooldown");
    CHECK_FALSE(s.desired);
    CHECK(std::string_view(s.accept(true,4,20))=="none");
    CHECK(std::string_view(s.accept(false,5,20))=="none");
    CHECK(std::string_view(s.accept(true,6,19))=="cooldown");
}

TEST_CASE("crawl bbox override registry isolates server client and rewind entities") {
    c::OverrideRegistry reg;
    CHECK_FALSE(reg.anyActive());
    CHECK(c::entityKey(0x12345678u, 0x9abcdef0u) == 0x123456789abcdef0ull);

    // Server override matches exact (registryId, entityId) only.
    reg.setServerRegistry(1);
    reg.setServerOverride(c::entityKey(1, 100), true);
    CHECK(reg.anyActive());
    CHECK(reg.match(1, 100, false).kind == c::OverrideMatch::Server);
    CHECK(reg.match(1, 101, false).kind == c::OverrideMatch::None);
    CHECK(reg.match(2, 100, false).kind == c::OverrideMatch::None);

    // Singleplayer client active: matches exact client + rewind entities, NEVER other server players.
    reg.setClientOverride(2, 200, true);
    CHECK(reg.match(1, 100, true).kind == c::OverrideMatch::Server);
    CHECK(reg.match(1, 101, true).kind == c::OverrideMatch::None);
    CHECK(reg.match(2, 200, true).kind == c::OverrideMatch::Client);
    CHECK(reg.match(2, 201, true).kind == c::OverrideMatch::None);
    CHECK(reg.match(2, 200, false).kind == c::OverrideMatch::None);
    auto rewindSp = reg.match(3, 5, true);
    CHECK(rewindSp.kind == c::OverrideMatch::ClientRewind);
    CHECK(rewindSp.clientRegistryId == 2);
    CHECK(rewindSp.hasServerRegistry);
    CHECK(rewindSp.serverRegistryId == 1);

    // Server registry ID 0 is handled accurately without sentinel collision.
    reg.clearServer();
    CHECK(reg.anyActive()); // client still active
    auto rewindBds = reg.match(3, 5, true);
    CHECK(rewindBds.kind == c::OverrideMatch::ClientRewind);
    CHECK_FALSE(rewindBds.hasServerRegistry);

    reg.setServerRegistry(0);
    CHECK(reg.match(0, 99, true).kind == c::OverrideMatch::None);
    reg.setServerOverride(c::entityKey(0, 99), true);
    CHECK(reg.match(0, 99, true).kind == c::OverrideMatch::Server);

    reg.clearAll();
    CHECK_FALSE(reg.anyActive());
    CHECK(reg.match(0, 99, true).kind == c::OverrideMatch::None);
    CHECK(reg.match(2, 200, true).kind == c::OverrideMatch::None);
    CHECK(reg.match(3, 5, true).kind == c::OverrideMatch::None);
}

TEST_CASE("crawl bbox tightening only clears stand and sneak and never weakens low ceiling") {
    for (unsigned mask = 0; mask < 8; ++mask) {
        bool stand = (mask & 1) != 0;
        bool sneak = (mask & 2) != 0;
        bool const crawlBefore = (mask & 4) != 0;
        bool crawl = crawlBefore;
        bool const standBefore = stand;
        bool const sneakBefore = sneak;
        c::tightenBoundingBoxRequest(stand, sneak);
        CHECK_FALSE(stand);
        CHECK_FALSE(sneak);
        // Never turns false -> true.
        if (!standBefore) CHECK_FALSE(stand);
        if (!sneakBefore) CHECK_FALSE(sneak);
        // Never touches unblockedToCrawl.
        CHECK(crawl == crawlBefore);
    }
}

TEST_CASE("crawl intent each failed eligibility check including water flying and jumping clears override") {
    struct Case { int id; char const* reason; };
    constexpr Case cases[] = {
        {0, "dead"}, {1, "spectator"}, {2, "riding"}, {3, "swimming"},
        {4, "in-water"}, {5, "flying"}, {6, "airborne"}, {7, "sleeping"},
        {8, "gliding"}, {9, "jumping"}, {10, "gun-policy"}, {11, "disabled"},
    };
    for (auto const& tc : cases) {
        c::State s; c::Checks checks;
        s.accept(true, 1, 10);
        CHECK(s.step(checks));
        switch (tc.id) {
        case 0: checks.alive=false; break;
        case 1: checks.spectator=true; break;
        case 2: checks.riding=true; break;
        case 3: checks.swimming=true; break;
        case 4: checks.inWater=true; break;
        case 5: checks.flying=true; break;
        case 6: checks.grounded=false; break;
        case 7: checks.sleeping=true; break;
        case 8: checks.gliding=true; break;
        case 9: checks.jumping=true; break;
        case 10: checks.gunAllowed=false; break;
        case 11: checks.enabled=false; break;
        }
        CHECK_FALSE(checks.allowed());
        CHECK(std::string_view(checks.reason()) == tc.reason);
        CHECK_FALSE(s.step(checks));
        CHECK_FALSE(s.desired);
        CHECK_FALSE(s.ownedIntent);
        CHECK_FALSE(s.step(checks));
    }
}

TEST_CASE("crawl intent jump helpers detect JumpDown even when native jumping is blocked") {
    for (unsigned mask = 0; mask < 8; ++mask) {
        bool a = (mask & 1) != 0, b = (mask & 2) != 0, d = (mask & 4) != 0;
        CHECK(c::hasClientJumpInput(a, b, d) == (a || b || d));
        CHECK(c::hasServerJumpInput(a, b, d) == (a || b || d));
    }
    // Specifically: raw/current JumpDown alone exits crawl even if MoveInputComponent::Flag::Jumping is false.
    CHECK(c::hasClientJumpInput(false, true, false));
    CHECK(c::hasClientJumpInput(false, false, true));
    // Specifically: PlayerAuthInput InputData::JumpDown (bit 3) alone exits crawl on server.
    CHECK(c::hasServerJumpInput(false, false, true));
}

TEST_CASE("crawl intent offline dimension and disable discard desired") {
    for (int i=0;i<3;++i) {
        c::State s; c::Checks checks; s.accept(true,1,1); CHECK(s.step(checks));
        if (i==0) checks.online=false;
        if (i==1) checks.sameScope=false;
        if (i==2) checks.enabled=false;
        CHECK_FALSE(s.step(checks));
        CHECK_FALSE(s.desired);
        CHECK(s.sequence==1);
        checks={}; CHECK_FALSE(s.step(checks));
    }
}

TEST_CASE("crawl input toggle keeps on release and exits on next press") {
    c::Input s;
    CHECK(s.key(true,true,0)); CHECK(s.desired);
    CHECK_FALSE(s.key(true,true,1));
    CHECK_FALSE(s.key(false,true,1)); CHECK(s.desired);
    CHECK(s.key(true,true,2)); CHECK_FALSE(s.desired);
    s.key(false,true,3);
    CHECK_FALSE(s.key(true,true,9));
    s.key(false,true,9);
    CHECK(s.key(true,true,10));
    CHECK(s.key(false,false,10)); CHECK_FALSE(s.desired);
}

TEST_CASE("crawl input hold releases immediately with cooldown") {
    c::Input s; s.hold=true;
    CHECK(s.key(true,true,0));
    CHECK(s.key(false,true,1)); CHECK_FALSE(s.desired);
    CHECK_FALSE(s.key(true,true,2));
    CHECK(s.key(true,true,10));
    s.clear(); CHECK_FALSE(s.desired); CHECK_FALSE(s.down);
}

TEST_CASE("crawl input resetSession clears cross-world cooldown while clear preserves in-world cooldown") {
    c::Input s;
    s.hold = true;
    CHECK(s.key(true, true, 27223));
    CHECK(s.desired);
    // In-world clear() keeps the 10-tick cooldown so rapid re-entry stays debounced.
    s.clear();
    CHECK_FALSE(s.desired);
    CHECK_FALSE(s.key(true, true, 27228));
    CHECK_FALSE(s.key(true, true, 5));

    // World switch resetSession() clears stale hasEnter/lastEnter so tick 5 succeeds.
    s.resetSession();
    CHECK_FALSE(s.hasEnter);
    CHECK(s.lastEnter == 0);
    CHECK(s.key(true, true, 5));
    CHECK(s.desired);
}

TEST_CASE("crawl config defaults migrate legacy json and preserve custom keys") {
    auto defaults = c::parseConfig(nlohmann::json::object());
    CHECK(defaults.enableCrawl);
    CHECK_FALSE(defaults.enableCrawlWithoutGun);
    CHECK(defaults.holdToCrawl);
    CHECK(defaults.keyEnabled);
    CHECK(defaults.crawlKey.key == 'C');
    CHECK(defaults.crawlKey.modifiers == 0);
    CHECK(defaults.configVersion == 2);
    CHECK(defaults.keyText() == "C");

    // Exact unmodified 0.4.155 defaults migrate once to v2 (preserving custom crawlKey & extra keys).
    nlohmann::json v1Defaults = {
        {"enableCrawl", true},
        {"enableCrawlWithoutGun", true},
        {"holdToCrawl", false},
        {"crawlKey", "Alt+X"},
        {"customUserFlag", 7}
    };
    auto migratedV1 = c::parseConfig(v1Defaults);
    CHECK(migratedV1.enableCrawl);
    CHECK_FALSE(migratedV1.enableCrawlWithoutGun);
    CHECK(migratedV1.holdToCrawl);
    CHECK(migratedV1.configVersion == 2);
    CHECK(migratedV1.keyText() == "Alt+X");
    c::applyConfigToJson(v1Defaults, migratedV1);
    CHECK(v1Defaults["configVersion"] == 2);
    CHECK(v1Defaults["enableCrawl"] == true);
    CHECK(v1Defaults["enableCrawlWithoutGun"] == false);
    CHECK(v1Defaults["holdToCrawl"] == true);
    CHECK(v1Defaults["crawlKey"] == "Alt+X");
    CHECK(v1Defaults["customUserFlag"] == 7);

    // Explicitly user-modified 0.4.155 settings are never overwritten by migration.
    auto userToggleGunOnly = c::parseConfig(nlohmann::json{
        {"enableCrawl", true}, {"enableCrawlWithoutGun", false}, {"holdToCrawl", false}
    });
    CHECK(userToggleGunOnly.enableCrawl);
    CHECK_FALSE(userToggleGunOnly.enableCrawlWithoutGun);
    CHECK_FALSE(userToggleGunOnly.holdToCrawl);
    CHECK(userToggleGunOnly.configVersion == 2);

    auto userHoldWithoutGun = c::parseConfig(nlohmann::json{
        {"enableCrawl", true}, {"enableCrawlWithoutGun", true}, {"holdToCrawl", true}
    });
    CHECK(userHoldWithoutGun.enableCrawl);
    CHECK(userHoldWithoutGun.enableCrawlWithoutGun);
    CHECK(userHoldWithoutGun.holdToCrawl);

    auto userDisabledCrawl = c::parseConfig(nlohmann::json{
        {"enableCrawl", false}, {"enableCrawlWithoutGun", true}, {"holdToCrawl", false}
    });
    CHECK_FALSE(userDisabledCrawl.enableCrawl);
    CHECK(userDisabledCrawl.enableCrawlWithoutGun);
    CHECK_FALSE(userDisabledCrawl.holdToCrawl);

    // v2 configs keep old values if the user explicitly opted back into them.
    auto explicitV2 = c::parseConfig(nlohmann::json{
        {"configVersion", 2}, {"enableCrawl", true}, {"enableCrawlWithoutGun", true}, {"holdToCrawl", false}
    });
    CHECK(explicitV2.enableCrawl);
    CHECK(explicitV2.enableCrawlWithoutGun);
    CHECK_FALSE(explicitV2.holdToCrawl);
    CHECK(explicitV2.configVersion == 2);

    // Custom toggle mode and chord key.
    auto custom = c::parseConfig(nlohmann::json{{"holdToCrawl", false}, {"crawlKey", "Alt+X"}});
    CHECK_FALSE(custom.holdToCrawl);
    CHECK(custom.keyEnabled);
    CHECK(custom.crawlKey.key == 'X');
    CHECK(custom.crawlKey.modifiers == tacz::gun::unload::Alt);
    CHECK(custom.keyText() == "Alt+X");

    // Disabled key and malformed entries fall back safely.
    auto disabled = c::parseConfig(nlohmann::json{{"crawlKey", "Disabled"}});
    CHECK_FALSE(disabled.keyEnabled);
    CHECK(disabled.keyText() == "Disabled");

    auto malformed = c::parseConfig(nlohmann::json{
        {"enableCrawl", "yes"}, {"enableCrawlWithoutGun", 123}, {"holdToCrawl", nullptr}, {"crawlKey", "NotAKey"}
    });
    CHECK(malformed.enableCrawl);
    CHECK_FALSE(malformed.enableCrawlWithoutGun);
    CHECK(malformed.holdToCrawl);
    CHECK(malformed.keyEnabled);
    CHECK(malformed.configVersion == 2);
    CHECK(malformed.keyText() == "C");
}

TEST_CASE("crawl key matching tolerates extra held modifiers such as sprint Ctrl or Shift") {
    using namespace tacz::gun::unload;
    KeyBinding plainC{'C', 0};
    CHECK(c::matchesCrawlKey(plainC, 'C', 0));
    CHECK(c::matchesCrawlKey(plainC, 'C', Ctrl));        // W+Ctrl+C
    CHECK(c::matchesCrawlKey(plainC, 'C', Shift));       // Shift+C
    CHECK(c::matchesCrawlKey(plainC, 'C', Alt | Ctrl | Shift));
    CHECK_FALSE(c::matchesCrawlKey(plainC, 'X', 0));
    CHECK_FALSE(c::matchesCrawlKey(plainC, 'X', Ctrl));

    KeyBinding altC{'C', Alt};
    CHECK(c::matchesCrawlKey(altC, 'C', Alt));
    CHECK(c::matchesCrawlKey(altC, 'C', Alt | Ctrl));
    CHECK(c::matchesCrawlKey(altC, 'C', Alt | Shift));
    CHECK_FALSE(c::matchesCrawlKey(altC, 'C', 0));
    CHECK_FALSE(c::matchesCrawlKey(altC, 'C', Ctrl));

    KeyBinding chordX{'X', Ctrl | Shift};
    CHECK(c::matchesCrawlKey(chordX, 'X', Ctrl | Shift));
    CHECK(c::matchesCrawlKey(chordX, 'X', Alt | Ctrl | Shift));
    CHECK_FALSE(c::matchesCrawlKey(chordX, 'X', Ctrl));
    CHECK_FALSE(c::matchesCrawlKey(chordX, 'X', Shift));
}

TEST_CASE("crawl intent detailed and heartbeat budgets are bounded independently") {
    tacz::gun::crawltrial::diagnostics::IntentLogBudget budget;
    for (uint64_t i=0;i<2048;++i) CHECK(budget.take(i*50));
    CHECK_FALSE(budget.take(200000));
    for (uint64_t i=0;i<45;++i) CHECK(budget.take(200000+i*2000,true));
    CHECK_FALSE(budget.take(400000,true));
    CHECK(budget.finish()); CHECK_FALSE(budget.finish()); CHECK_FALSE(budget.take(500000));
    budget={};
    for (int i=0;i<64;++i) CHECK(budget.take(1));
    CHECK_FALSE(budget.take(1)); CHECK(budget.take(1000));
}
