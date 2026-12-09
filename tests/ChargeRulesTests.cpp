#include <doctest/doctest.h>

#include <filesystem>
#include <limits>
#include "gun/ChargeRules.h"
#include "gun/SyncedShooterData.h"
#include "lua/ScriptApi.h"
#include "pack/GunPackLoader.h"
#include "pack/GunPackParser.h"

using namespace tacz;

TEST_CASE("Charge action matrix follows Java isCharge and semi success guard even with a synced grant") {
    for (auto type : {pack::ChargeType::Auto, pack::ChargeType::Hold, pack::ChargeType::Delay})
    for (bool down : {false, true}) for (bool continuous : {false, true})
    for (bool succeeded : {false, true}) for (bool ready : {false, true}) {
        pack::ChargeData data; data.type = type;
        gun::ClientTickGate gate;
        bool isCharge = down && (continuous || !succeeded);
        bool canShoot = ready && (type == pack::ChargeType::Delay
            || (type == pack::ChargeType::Auto ? isCharge : !isCharge));
        bool attempt = canShoot && (continuous || !succeeded);
        auto action = gun::clientChargeActions(&data, down, continuous, succeeded, ready, 1, 1, 2, 1, true, gate, 1);
        CAPTURE(static_cast<int>(type));
        CAPTURE(down);
        CAPTURE(continuous);
        CAPTURE(succeeded);
        CAPTURE(ready);
        CHECK(action.attemptShoot == attempt);
        CHECK(action.cancelReload == (isCharge || attempt));
    }
}

TEST_CASE("Taurus semi reload interruption rearms when release and repress occur between frames") {
    pack::ChargeData charge;
    gun::ClientTickGate gate;
    bool lastSucceeded = true; // previous shot, no release frame observed yet
    // Input callback receives up then down before frame(): triggerDown is true again.
    bool triggerDown = true, releasedSinceFrame = true;
    // Retained release must clear success even though triggerDown is true again.
    lastSucceeded = gun::clientShotSucceededAfterInput(lastSucceeded, triggerDown, releasedSinceFrame);
    auto action = gun::clientChargeActions(&charge, triggerDown, false, lastSucceeded, false,
        1, 1, 0, 0, true, gate, 10);
    CAPTURE(releasedSinceFrame);
    CHECK(action.cancelReload);
    CHECK_FALSE(action.attemptShoot);
}

TEST_CASE("Semi success latch remains consumed while held and clears on observed or queued release") {
    for (bool succeeded : {false, true}) for (bool down : {false, true}) for (bool released : {false, true}) {
        CHECK(gun::clientShotSucceededAfterInput(succeeded, down, released) == (succeeded && down && !released));
    }
}

TEST_CASE("Retained trigger release also rearms existing server semi charge input without granting a shot") {
    pack::ChargeData data; data.increasePerTick = .1f; data.maxCharge = .2f;
    gun::ChargeState server;
    server.input(true); server.tick(&data, true, true, false); server.tick(&data, true, true, false);
    REQUIRE(server.ready);
    server.fired(data);
    REQUIRE(server.succeeded);
    // A held packet alone cannot rearm. The client now forwards the queued up first.
    server.input(true);
    server.tick(&data, true, true, false);
    CHECK_FALSE(server.ready);
    server.input(false); server.input(true);
    CHECK_FALSE(server.succeeded);
    CHECK_FALSE(server.ready);
    server.tick(&data, false, true, false); // ongoing reload still prohibits grants
    CHECK_FALSE(server.ready);
    server.clear(); server.input(true); // normal completed reload clears progress
    server.tick(&data, true, true, false);
    CHECK_FALSE(server.ready);
    server.tick(&data, true, true, false);
    CHECK(server.ready);
}

TEST_CASE("Charge reload interruption responds before a server grant without shooting") {
    gun::ClientTickGate gate;
    for (auto type : {pack::ChargeType::Auto, pack::ChargeType::Hold, pack::ChargeType::Delay}) {
        pack::ChargeData d; d.type = type;
        gate.reset();
        auto action = gun::clientChargeActions(&d, true, false, false, false, 1, 1, 0, 0, true, gate, 7);
        CHECK(action.cancelReload); // round-by-round feeding, no ready grant
        CHECK_FALSE(action.attemptShoot);
    }
}

TEST_CASE("Charge reload cancellation remains once per client tick and uses Java isCharge input") {
    pack::ChargeData d;
    gun::ClientTickGate gate;
    auto decide = [&](bool held, bool continuous, bool succeeded, bool reloading, uint64_t tick) {
        return gun::clientChargeActions(&d, held, continuous, succeeded, false, 1, 1, 0, 0, reloading, gate, tick);
    };
    CHECK_FALSE(decide(true, false, false, false, 7).cancelReload);
    CHECK(decide(true, false, false, true, 7).cancelReload); // non-reload did not consume gate
    for (int frame = 0; frame < 8; ++frame) {
        auto action = decide(true, false, false, true, 7);
        CHECK_FALSE(action.cancelReload);
        CHECK_FALSE(action.attemptShoot);
    }
    CHECK_FALSE(decide(false, false, false, true, 7).cancelReload);
    CHECK_FALSE(decide(true, false, false, true, 7).cancelReload); // release never rearms gate
    CHECK(decide(true, false, false, true, 8).cancelReload);
    CHECK_FALSE(decide(true, false, true, true, 9).cancelReload); // successful SEMI held press
    CHECK(decide(true, true, true, true, 9).cancelReload); // AUTO/continuous BURST
    gate.reset();
    CHECK(decide(true, false, false, true, 9).cancelReload);
    for (auto type : {pack::ChargeType::Auto, pack::ChargeType::Hold, pack::ChargeType::Delay}) {
        d.type = type;
        auto released = decide(false, false, false, true, 10);
        CHECK_FALSE(released.cancelReload);
        CHECK_FALSE(released.attemptShoot);
        auto idle = decide(true, false, false, false, 10);
        CHECK_FALSE(idle.cancelReload);
        CHECK_FALSE(idle.attemptShoot);
    }
}

TEST_CASE("Charge input actions preserve ordinary guns and scope and sequence authorization") {
    gun::ClientTickGate gate;
    for (bool held : {false, true}) for (bool continuous : {false, true}) for (bool succeeded : {false, true}) {
        gate.reset();
        auto action = gun::clientChargeActions(nullptr, held, continuous, succeeded, false, 9, 1, 0, 0, true, gate, 1);
        bool expected = held && (continuous || !succeeded);
        CHECK(action.cancelReload == expected);
        CHECK(action.attemptShoot == expected);
    }
    pack::ChargeData d;
    for (bool ready : {false, true}) for (int64_t scope : {1, 2}) for (int64_t sequence : {4, 5}) {
        auto action = gun::clientChargeActions(&d, true, false, false, ready, scope, 1, sequence, 4, false, gate, 2);
        CHECK_FALSE(action.cancelReload);
        CHECK(action.attemptShoot == (ready && scope == 1 && sequence != 4));
    }
    d.type = pack::ChargeType::Hold;
    CHECK_FALSE(gun::clientChargeActions(&d, true, false, false, true, 1, 1, 5, 4, false, gate, 3).attemptShoot);
    CHECK(gun::clientChargeActions(&d, false, false, false, true, 1, 1, 5, 4, false, gate, 3).attemptShoot);
    d.type = pack::ChargeType::Delay;
    CHECK(gun::clientChargeActions(&d, false, false, false, true, 1, 1, 5, 4, false, gate, 3).attemptShoot);
}

TEST_CASE("Charge cancelled reload waits for authoritative ticks and cannot create a ready grant") {
    pack::ChargeData d;
    d.increasePerTick = .25f; d.decreasePerTick = .125f; d.decreaseOnFire = 1;
    gun::ChargeState server;
    gun::ClientTickGate gate;
    server.input(true);
    server.tick(&d, false, true, false); // reload preCheck -> IS_RELOADING
    auto cancel = gun::clientChargeActions(&d, true, false, false, server.ready, 1, 1,
        server.readySequence, 0, true, gate, 1);
    REQUIRE(cancel.cancelReload);
    CHECK_FALSE(cancel.attemptShoot);
    CHECK_FALSE(server.accepts(server.readySequence));
    // interrupt_reload requests a stop; the current shell/finishing animation may still run.
    for (int i = 0; i < 3; ++i) server.tick(&d, false, true, false);
    CHECK(server.progress == 0);
    CHECK(server.readySequence == 0);
    for (int i = 0; i < 3; ++i) {
        server.tick(&d, true, true, false); // tickReload finally reported idle
        auto waiting = gun::clientChargeActions(&d, true, false, false, server.ready, 1, 1,
            server.readySequence, 0, false, gate, 2 + i);
        CHECK_FALSE(waiting.cancelReload);
        CHECK_FALSE(waiting.attemptShoot);
        CHECK_FALSE(server.ready);
    }
    server.tick(&d, true, true, false);
    REQUIRE(server.ready);
    auto fire = gun::clientChargeActions(&d, true, false, false, server.ready, 1, 1,
        server.readySequence, 0, false, gate, 5);
    CHECK_FALSE(fire.cancelReload);
    CHECK(fire.attemptShoot);
    auto granted = server.readySequence;
    REQUIRE(server.accepts(granted));
    server.fired(d);
    CHECK_FALSE(server.accepts(granted));
}

TEST_CASE("Charge reload blocking decays AUTO and DELAY but preserves HOLD threshold without grant") {
    for (auto type : {pack::ChargeType::Auto, pack::ChargeType::Hold, pack::ChargeType::Delay}) {
        pack::ChargeData d; d.type = type;
        d.increasePerTick = .25f; d.decreasePerTick = .125f; d.fireThreshold = .5f;
        gun::ChargeState server;
        server.input(true);
        server.tick(&d, true, true, false);
        server.tick(&d, true, true, false);
        server.tick(&d, false, true, false); // same canCharge=false as tickCharge while reloading
        CHECK_FALSE(server.ready);
        CHECK(server.readySequence == 0);
        CHECK(server.progress == (type == pack::ChargeType::Hold ? .5f : .375f));
        if (type != pack::ChargeType::Hold) CHECK_FALSE(server.charging);
        server.clear(); server.input(true); server.tick(&d, true, true, false);
        server.tick(&d, false, true, false); // HOLD below threshold decays too
        CHECK(server.progress == .125f);
        CHECK_FALSE(server.charging);
        CHECK_FALSE(server.ready);
    }
}

TEST_CASE("Charge data is per fire mode and uses Java POJO defaults") {
    auto data = pack::parseGunData(pack::parseJsonText(R"({"charging":{"semi":{},"auto":{
        "type":"hold","increase_per_tick":0.1,"decrease_per_tick":0.2,"decrease_on_fire":0.8,
        "max_charge":2,"fire_threshold":1,"charge_during_cooldown":false},"burst":null}})"));
    REQUIRE(data.chargeDataFor(pack::FireMode::Semi));
    auto const& d = *data.chargeDataFor(pack::FireMode::Semi);
    CHECK(d.type == pack::ChargeType::Auto);
    CHECK(d.increasePerTick == .2f);
    CHECK(d.decreasePerTick == .5f);
    CHECK(d.decreaseOnFire == 0);
    CHECK(d.maxCharge == 1);
    CHECK(d.fireThreshold == .6f);
    CHECK(d.chargeDuringCooldown);
    auto hold = data.chargeDataFor(pack::FireMode::Auto);
    REQUIRE(hold);
    CHECK(hold->type == pack::ChargeType::Hold);
    CHECK(hold->increasePerTick == .1f);
    CHECK(hold->decreasePerTick == .2f);
    CHECK(hold->decreaseOnFire == .8f);
    CHECK(hold->maxCharge == 2);
    CHECK(hold->fireThreshold == 1);
    CHECK_FALSE(hold->chargeDuringCooldown);
    CHECK_FALSE(data.chargeDataFor(pack::FireMode::Burst));
    CHECK_FALSE(data.chargeDataFor(std::nullopt));
}

TEST_CASE("Charge AUTO requires maximum not HOLD threshold and early release decays") {
    pack::ChargeData d;
    d.increasePerTick = .25f;
    d.decreasePerTick = .125f;
    d.decreaseOnFire = 1;
    d.fireThreshold = .5f;
    gun::ChargeState s;
    s.input(true);
    s.tick(&d, true, true, false);
    s.tick(&d, true, true, false);
    CHECK(s.progress == .5f);
    CHECK(s.charging);
    CHECK_FALSE(s.ready);
    s.input(false);
    s.tick(&d, true, true, false);
    CHECK(s.progress == .375f);
    CHECK_FALSE(s.charging);
    CHECK_FALSE(s.ready);
    s.input(true);
    for (int i = 0; i < 3; ++i) s.tick(&d, true, true, false);
    CHECK(s.progress == 1);
    REQUIRE(s.ready);
    auto sequence = s.readySequence;
    CHECK(s.accepts(sequence));
    CHECK_FALSE(s.accepts(sequence - 1));
    s.fired(d);
    CHECK(s.firedProgress == 1);
    CHECK(s.progress == 0);
    CHECK_FALSE(s.accepts(sequence));
    for (int i = 0; i < 10; ++i) s.tick(&d, true, true, false);
    CHECK_FALSE(s.ready); // SEMI consumes held press only on success
    CHECK(s.progress == 0);
    s.input(false); s.input(true);
    for (int i = 0; i < 4; ++i) s.tick(&d, true, true, false);
    CHECK(s.ready);
    CHECK(s.readySequence > sequence);
}

TEST_CASE("Charge HOLD shoots at release threshold inclusive and keeps residual Java behavior") {
    pack::ChargeData d;
    d.type = pack::ChargeType::Hold;
    d.increasePerTick = .25f;
    d.fireThreshold = .5f;
    d.decreasePerTick = .125f;
    d.decreaseOnFire = .25f;
    gun::ChargeState s;
    s.input(true); s.tick(&d, true, true, false);
    s.input(false); s.tick(&d, true, true, false);
    CHECK_FALSE(s.ready);
    CHECK(s.progress == .125f);
    s.clear(); s.input(true);
    for (int i = 0; i < 2; ++i) s.tick(&d, true, true, false);
    CHECK_FALSE(s.ready);
    s.input(false); s.tick(&d, true, true, false);
    REQUIRE(s.ready);
    CHECK(s.progress == .5f);
    s.fired(d);
    CHECK(s.firedProgress == .5f);
    s.tick(&d, true, true, false);
    CHECK_FALSE(s.ready);
    CHECK(s.progress == .125f);
    s.clear(); s.input(true);
    for (int i = 0; i < 4; ++i) s.tick(&d, true, true, false);
    s.input(false); s.tick(&d, true, true, false); s.fired(d);
    s.tick(&d, true, true, false);
    CHECK(s.ready); // Java intentionally refires residual HOLD charge >= threshold
}

TEST_CASE("Charge DELAY keeps charging after release and always resets on fire") {
    pack::ChargeData d;
    d.type = pack::ChargeType::Delay;
    d.increasePerTick = .25f;
    gun::ChargeState s;
    s.input(true); s.tick(&d, true, true, false);
    s.input(false);
    for (int i = 0; i < 3; ++i) s.tick(&d, true, true, false);
    REQUIRE(s.ready);
    CHECK(s.charging);
    s.fired(d);
    CHECK(s.progress == 0);
    s.tick(&d, true, true, false);
    CHECK_FALSE(s.ready);
    CHECK_FALSE(s.charging);
}

TEST_CASE("Charge cooldown policy and AUTO continuous carry follow Java") {
    pack::ChargeData d;
    d.increasePerTick = .25f;
    gun::ChargeState s;
    s.input(true);
    for (int i = 0; i < 4; ++i) s.tick(&d, true, false, true);
    CHECK(s.progress == 1);
    CHECK_FALSE(s.ready);
    s.tick(&d, true, true, true);
    REQUIRE(s.ready);
    s.fired(d);
    CHECK(s.progress == 1); // decrease_on_fire defaults zero
    s.tick(&d, true, true, true);
    CHECK(s.ready);
    d.chargeDuringCooldown = false;
    s.clear(); s.input(true);
    s.tick(&d, true, false, true);
    CHECK(s.progress == 0);
    s.tick(&d, true, true, true);
    CHECK(s.progress == .25f);
}

TEST_CASE("Charge blocked actions decay without granting shots and lifecycle clear invalidates grants") {
    for (auto type : {pack::ChargeType::Auto, pack::ChargeType::Hold, pack::ChargeType::Delay}) {
        pack::ChargeData d;
        d.type = type; d.increasePerTick = .25f; d.decreasePerTick = .125f;
        gun::ChargeState s;
        s.input(true);
        for (int i = 0; i < 4; ++i) s.tick(&d, true, true, false);
        s.input(false);
        s.tick(&d, false, true, false); // reload/draw/bolt/no ammo: never an accepted release
        CHECK_FALSE(s.ready);
        auto sequence = s.readySequence;
        s.clear(); // reload accepted, switch, death, dimension, menu, exit
        CHECK(s.progress == 0);
        CHECK(s.firedProgress == 0);
        CHECK_FALSE(s.held);
        CHECK_FALSE(s.charging);
        CHECK_FALSE(s.accepts(sequence));
        s.input(true);
        for (int i = 0; i < 4; ++i) s.tick(&d, true, true, false);
        s.input(false); s.tick(&d, true, true, false);
        if (s.ready) CHECK(s.readySequence > sequence);
    }
}

TEST_CASE("Charge invalid data fails closed with no nonfinite synchronized amounts") {
    pack::ChargeData d;
    gun::ChargeState s;
    for (float bad : {-1.f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        d.increasePerTick = bad; s.input(true); s.tick(&d, true, true, true);
        CHECK(s.progress == 0);
        CHECK_FALSE(s.ready);
    }
    d = {}; d.type.reset(); s.tick(&d, true, true, true);
    CHECK_FALSE(s.ready);
}

TEST_CASE("Charge sync roundtrip scopes grants and world replacement clears them") {
    gun::sync::Snapshot state;
    state.set({gun::sync::Key::ChargeProgress, .75f});
    state.set({gun::sync::Key::IsCharging, true});
    state.set({gun::sync::Key::ChargeReady, true});
    state.set({gun::sync::Key::ChargeSequence, int64_t{12}});
    state.set({gun::sync::Key::ChargeScope, int64_t{3}});
    auto decoded = gun::sync::decode(gun::sync::encode(gun::sync::full(42, state)));
    REQUIRE(decoded);
    gun::sync::EntityStore store; store.begin(1);
    REQUIRE(store.apply(1, decoded.message));
    CHECK(store.local(1, 42).chargeProgress() == .75f);
    CHECK(store.local(1, 42).isCharging());
    CHECK(store.local(1, 42).chargeReady());
    CHECK(store.local(1, 42).chargeSequence() == 12);
    CHECK(store.local(1, 42).chargeScope() == 3);
    store.begin(2);
    CHECK_FALSE(store.apply(1, decoded.message));
    CHECK_FALSE(store.local(2, 42).chargeReady());
    CHECK(store.local(2, 42).chargeProgress() == 0);
}

TEST_CASE("Charge script API exposes last accepted charge in current fire mode") {
    pack::GunData d;
    d.charging[pack::FireMode::Semi] = {};
    lua::ScriptApi api;
    api.data = &d; api.fireMode = pack::FireMode::Semi; api.chargeProgress = .75f;
    CHECK(api.hasChargeData());
    CHECK(api.getMaxCharge() == 1);
    CHECK(api.getFireThreshold() == .6f);
    CHECK(api.getChargeProgress() == .75f);
    CHECK(api.getChargeRatio() == .75f);
    api.chargeProgress = 2; CHECK(api.getChargeRatio() == 1);
    api.fireMode = pack::FireMode::Auto;
    CHECK_FALSE(api.hasChargeData());
    CHECK(api.getMaxCharge() == 0);
    CHECK(api.getFireThreshold() == 0);
    CHECK(api.getChargeRatio() == 0);
}

TEST_CASE("Charge reference revolvers parse their actual per-mode configuration") {
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::u8path(TACZ_DEFAULT_PACK_DIR)));
    pack::GunPackRegistry registry;
    registry.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    for (auto name : {"rhino357", "taurus500", "taurus943"}) {
        auto entry = registry.gun({"tacz", name});
        REQUIRE(entry);
        auto charge = entry->data.chargeDataFor(pack::FireMode::Semi);
        REQUIRE(charge);
        REQUIRE(gun::ChargeState::valid(*charge));
        gun::ChargeState state; state.input(true);
        int ticks = 0;
        while (!state.ready && ticks++ < 100) state.tick(charge, true, true, false);
        CHECK(state.ready);
        CHECK(state.progress == charge->maxCharge);
    }
}
