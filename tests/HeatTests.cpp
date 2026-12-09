#include <doctest/doctest.h>
#include <limits>
#include "gun/HeatRules.h"
#include "gun/HeatSync.h"
#include "gun/ShootRules.h"
#include "gun/SyncedShooterData.h"
#include "model/HeatHud.h"
#include "pack/PackItems.h"

using namespace tacz;
TEST_CASE("Heat default shot clamps max and locks once per round") {
    pack::GunHeatData data; data.max=10; data.perShot=3;
    gun::HeatState state;
    for (int i=0;i<3;++i) gun::addShotHeat(data,state);
    CHECK(state.amount==9); CHECK_FALSE(state.locked);
    gun::addShotHeat(data,state); CHECK(state.amount==10); CHECK(state.locked);
    gun::addShotHeat(data,state); CHECK(state.amount==10);
    CHECK(gun::storedHeat(-1)==0); CHECK(gun::storedHeat(std::numeric_limits<float>::quiet_NaN())==0);
}
TEST_CASE("Heat cooling uses total elapsed every tick and inclusive cooling delay") {
    pack::GunHeatData data; data.coolingDelay=1000; data.coolingMultiplier=10;
    gun::HeatState state{10,false};
    gun::coolHeat(data,state,1999,1000); CHECK(state.amount==10);
    gun::coolHeat(data,state,2000,1000); CHECK(state.amount==9);
    gun::coolHeat(data,state,2050,1000); CHECK(state.amount==doctest::Approx(7.95f));
    // Repeated same-time tick repeats the subtraction; timestamp is not advanced.
    gun::coolHeat(data,state,2050,1000); CHECK(state.amount==doctest::Approx(6.9f));
    gun::coolHeat(data,state,20000,1000); CHECK(state.amount==0); CHECK_FALSE(state.locked);
    state={10,false}; gun::coolHeat(data,state,999,1000); CHECK(state.amount==10);
    data.coolingDelay=0; gun::coolHeat(data,state,1000,1000); CHECK(state.amount==10);
    gun::coolHeat(data,state,1001,1000); CHECK(state.amount<10);
}
TEST_CASE("Overheat holds until inclusive overheat time then stays locked until zero") {
    pack::GunHeatData data; data.overHeatTime=3000; data.coolingDelay=0; data.coolingMultiplier=10;
    gun::HeatState state{10,true};
    gun::coolHeat(data,state,3999,1000); CHECK(state.amount==10); CHECK(state.locked);
    gun::coolHeat(data,state,4000,1000); CHECK(state.amount==7); CHECK(state.locked);
    gun::coolHeat(data,state,5000,1000); CHECK(state.amount==3); CHECK(state.locked);
    gun::coolHeat(data,state,6000,1000); CHECK(state.amount==0); CHECK_FALSE(state.locked);
    state={0,true}; gun::coolHeat(data,state,100000,1000); CHECK(state.locked); // Java early return
    state={10,true}; data.overHeatTime=0; gun::coolHeat(data,state,1000,1000); CHECK(state.amount==10);
    gun::coolHeat(data,state,1001,1000); CHECK(state.amount<10);
}
TEST_CASE("Heat draw resets cooling clock while item value and lock persist") {
    pack::GunHeatData data; data.coolingMultiplier=10;
    gun::HeatState item{30,true}, other{};
    auto saved=item;
    // No tick on unheld items; draw supplies a fresh shooter timestamp.
    gun::coolHeat(data,item,50000,50000); CHECK(item==saved); CHECK(other.amount==0);
    gun::coolHeat(data,item,52999,50000); CHECK(item==saved);
    gun::coolHeat(data,item,53000,50000); CHECK(item.amount==27); CHECK(item.locked);
}
TEST_CASE("Heat rpm truncates after cache clamp and spread lerp is captured before shot") {
    pack::GunData data; data.rpm=601; data.heat=pack::GunHeatData{};
    auto& h=*data.heat; h.max=100; h.minRpmMod=.5f; h.maxRpmMod=1.5f;
    h.minInaccuracy=1; h.maxInaccuracy=3;
    CHECK(gun::shootIntervalMs(data,pack::FireMode::Auto,0)==200);
    CHECK(gun::shootIntervalMs(data,pack::FireMode::Auto,50)==99);
    CHECK(gun::shootIntervalMs(data,pack::FireMode::Auto,100)==66);
    data.rpm=2400; CHECK(gun::shootIntervalMs(data,pack::FireMode::Auto,100)==33);
    CHECK(gun::heatInaccuracyMod(h,50)==2); CHECK(gun::heatInaccuracyMod(h,150)==4);
    CHECK(gun::heatProgress(h,150)==1); CHECK(gun::heatProgress(h,-1)==0);
    data.burst.minInterval=.5f; CHECK(gun::triggerIntervalMs(data,pack::FireMode::Burst,100)==500);
    CHECK(gun::serverCooldownMs(data,pack::FireMode::Auto,1000,1000,100)==28);
    CHECK(gun::clientCooldownMs(data,pack::FireMode::Auto,1000,1000,100)==33);
    h.minRpmMod=h.maxRpmMod=0; CHECK(gun::shootIntervalMs(data,pack::FireMode::Auto,0)==60000);
    h.max=0; CHECK(gun::heatProgress(h,10)==0);
}
TEST_CASE("Heat sync roundtrip dirty zero and retired world cleanup") {
    gun::sync::Snapshot state; gun::sync::Baseline baseline;
    auto id=gun::heatIdentity({"fixture","heat"},1);
    CHECK(id!=gun::heatIdentity({"fixture","heat"},2));
    CHECK(id!=gun::heatIdentity({"fixture","other"},1));
    state.set({gun::sync::Key::HeatAmount,100.f}); state.set({gun::sync::Key::IsOverheatLocked,true});
    state.set({gun::sync::Key::HeatIdentity,id});
    auto decoded=gun::sync::decode(gun::sync::encode(gun::sync::full(7,state))); REQUIRE(decoded);
    gun::sync::EntityStore store; store.begin(1); REQUIRE(store.apply(1,decoded.message));
    CHECK(store.local(1,7).heatAmount()==100); CHECK(store.local(1,7).isOverheatLocked());
    CHECK(store.local(1,7).heatIdentity()==id);
    baseline.commit(state); state.set({gun::sync::Key::HeatAmount,0.f}); state.set({gun::sync::Key::IsOverheatLocked,false});
    auto dirty=baseline.changed(7,state); REQUIRE(dirty.entries.size()==2); store.apply(1,dirty);
    CHECK(store.local(1,7).heatAmount()==0); CHECK_FALSE(store.local(1,7).isOverheatLocked());
    store.clear(); store.begin(2); CHECK_FALSE(store.apply(1,decoded.message)); CHECK(store.local(2,7).heatAmount()==0);
}
TEST_CASE("Heat fresh item initialization is float and HUD shows lock with priority") {
    pack::GunData data; pack::ItemIdentity id{pack::ItemKind::Gun,{"fixture","heat"}};
    CHECK_FALSE(pack::itemUserData(id,&data).contains("HeatAmount"));
    data.heat=pack::GunHeatData{}; auto tag=pack::itemUserData(id,&data);
    CHECK(tag["HeatAmount"].is_number_float()); CHECK(tag["HeatAmount"]==0);
    CHECK(model::heatHud::label(.125f,false)=="12.5%"); CHECK(model::heatHud::label(1,true)=="!OVERHEAT!");
    CHECK(model::heatHud::color(0,false,0)==0xFFFFFF); CHECK(model::heatHud::color(1,false,0)==0xFF0000);
    CHECK(model::heatHud::color(.5f,true,0)==0xFF0000); CHECK(model::heatHud::color(.5f,true,10)==0xFFFF00);
    CHECK(model::heatHud::scale(.25f,0)==doctest::Approx(.3f));
    CHECK(model::heatHud::scale(.75f,0)==.75f);
}
