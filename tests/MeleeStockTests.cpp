#include <doctest/doctest.h>
#include "gun/MeleeProtocol.h"
#include "gun/BulletKnockback.h"
#include "gun/ClientStateLock.h"
#include "gun/ClientWorldSession.h"
#include <limits>
#include <fstream>
#include <filesystem>
#include <iterator>

using namespace tacz;
namespace m=gun::melee;
namespace {
m::Action action(float prep=.1f,float cooldown=1.f,float damage=2.f) {
    pack::GunMeleeData base; base.cooldown=cooldown; base.defaultMelee=pack::GunDefaultMeleeData{};
    base.defaultMelee->prep=prep; base.defaultMelee->damage=damage;
    return *m::resolve(base);
}
m::Scope hold() { return {1,2,3,0,0,"tacz:ak47",{2,1,0}}; }
m::Result result() { return {1,2,0,1,7,33,"tacz:ak47",m::Source::Default,true,m::Reason::None}; }
}
TEST_CASE("M3 request codec is bounded canonical atomic and versioned") {
    m::Request r{1,0,"tacz:ak47"}; auto b=m::encode(r);
    CHECK(m::decodeRequest(b)==r);
    for (size_t n=0;n<b.size();++n) CHECK_FALSE(m::decodeRequest(b.substr(0,n)));
    CHECK_FALSE(m::decodeRequest(b+"x"));
    b[0]=2; CHECK_FALSE(m::decodeRequest(b)); b=m::encode(r);
    for (int i=4;i<12;++i) b[i]=char(255); CHECK_FALSE(m::decodeRequest(b));
    for (auto seq:{uint64_t{0},uint64_t{INT64_MAX}+1,UINT64_MAX}) { r.sequence=seq; CHECK_THROWS(m::encode(r)); }
    r={1,9,"tacz:ak47"}; CHECK_THROWS(m::encode(r));
    r={1,0,"tacz:"+std::string(251,'a')}; CHECK(m::decodeRequest(m::encode(r))==r);
    r.gunId+='a'; CHECK_THROWS(m::encode(r));
    r.gunId="AK47"; CHECK_THROWS(m::encode(r));
}
TEST_CASE("M3 action codec rejects invalid source status reason length and truncation") {
    auto r=result(); auto b=m::encode(r); CHECK(m::decodeResult(b)==r);
    for (size_t n=0;n<b.size();++n) CHECK_FALSE(m::decodeResult(b.substr(0,n)));
    CHECK_FALSE(m::decodeResult(b+"x"));
    for (int offset:{1,2,3}) { auto bad=b; bad[bad.size()-offset]=char(255); CHECK_FALSE(m::decodeResult(bad)); }
    b[0]=99; CHECK_FALSE(m::decodeResult(b));
    r.accepted=false; CHECK_THROWS(m::encode(r));
    r.reason=m::Reason::Cooldown; CHECK(m::decodeResult(m::encode(r))==r);
    r.life=0; CHECK_THROWS(m::encode(r));
}
TEST_CASE("M3 replay ledger consumes requests before work and survives weapon life changes") {
    m::Ledger ledger; m::Request r{3,0,"tacz:ak47"};
    CHECK(ledger.consume(r,1)==m::Reason::None);
    CHECK(ledger.consume(r,1)==m::Reason::Replay);
    r.sequence=2; CHECK(ledger.consume(r,2)==m::Reason::Replay);
    r.sequence=4; CHECK(ledger.consume(r,2)==m::Reason::None);
    for (uint64_t n=5;n<35;++n) { r.sequence=n; CHECK(ledger.consume(r,2)==m::Reason::None); }
    r.sequence=36; CHECK(ledger.consume(r,2)==m::Reason::Budget);
    CHECK(ledger.consume(r,3)==m::Reason::Replay);
    r.sequence=37; CHECK(ledger.consume(r,3)==m::Reason::None);
}
TEST_CASE("M3 prep follows Java decrement return then resolve and never runs twice") {
    for (float seconds:{0.f,.05f,.1f,.2f,1.f}) {
        m::State state; auto a=action(seconds); auto scope=hold();
        REQUIRE(state.begin(a,scope,1000,1,1,1));
        for (int n=0;n<int(seconds*20);++n) CHECK_FALSE(state.tick(scope));
        CHECK(state.tick(scope)); CHECK_FALSE(state.tick(scope));
    }
}
TEST_CASE("M3 prep longer than cooldown cannot be replaced even at zero remaining milliseconds") {
    m::State state; auto scope=hold(); REQUIRE(state.begin(action(1,.01f),scope,1000,1,1,1));
    CHECK(state.cooldown(1010)==0); CHECK(state.gate(1010,2)==m::Reason::Preparing);
    CHECK_FALSE(state.begin(action(),scope,1010,2,2,2));
    CHECK(state.requestSequence==1); CHECK(state.prep.remaining==20);
    for (int n=0;n<20;++n) CHECK_FALSE(state.tick(scope));
    CHECK(state.tick(scope));
    CHECK(state.begin(action(),scope,2000,3,2,2));
}
TEST_CASE("M3 cooldown uses accept timestamp float truncation and five millisecond tolerance") {
    m::State state; REQUIRE(state.begin(action(0,.5f),hold(),1000,1,1,1));
    CHECK(state.cooldown(1494)==1); CHECK(state.cooldown(1495)==0);
    CHECK(state.cooldown(900)==495);
    CHECK(state.tick(hold()));
    CHECK(state.gate(1495,1)==m::Reason::Budget);
    CHECK(state.gate(1495,2)==m::Reason::None);
}
TEST_CASE("M3 observed replacement slot gun life dimension world and generation cancel preparation") {
    for (int variant=0;variant<9;++variant) {
        m::State state; auto scope=hold(); REQUIRE(state.begin(action(),scope,1000,1,1,1));
        switch (variant) {
        case 0: ++scope.world; break;
        case 1: ++scope.life; break;
        case 2: ++scope.selection; break;
        case 3: ++scope.dimension; break;
        case 4: ++scope.slot; break;
        case 5: scope.gunId="tacz:m870"; break;
        case 6: ++scope.stamp.revision; break;
        case 7: scope.stamp={}; break;
        case 8: ++scope.packs; break;
        }
        CHECK_FALSE(state.tick(scope)); CHECK(state.prep.remaining==-1); CHECK_FALSE(state.action);
        CHECK_FALSE(state.tick(hold()));
    }
}
TEST_CASE("M3 monotonic action clock excludes observed pause and world reset") {
    m::ActionClock clock; clock.sample(1000,false); CHECK(clock.now(1020)==20);
    clock.sample(1050,false); CHECK(clock.now(1060)==60);
    clock.sample(1100,true); CHECK(clock.now(9000)==60);
    clock.sample(9000,false); CHECK(clock.now(9050)==110);
    clock={}; clock.sample(9500,false); CHECK(clock.now(9500)==0);
    clock.sample(20000,false); CHECK(clock.now(20000)==50); // callback gap cannot consume paused seconds
}
TEST_CASE("M3 client result matcher rejects late worlds holds inventory and action replays") {
    m::Cursor cursor; m::LocalScope scope{4,33,1,0,0,"tacz:ak47"}; m::Request request{1,0,"tacz:ak47"};
    auto r=result(); cursor.expect(request,scope,1000);
    auto changed=scope; ++changed.world; CHECK_FALSE(cursor.accept(r,changed));
    changed=scope; ++changed.inventory; CHECK_FALSE(cursor.accept(r,changed));
    changed=scope; ++changed.dimension; CHECK_FALSE(cursor.accept(r,changed));
    changed=scope; ++changed.slot; CHECK_FALSE(cursor.accept(r,changed));
    CHECK(cursor.accept(r,scope)); CHECK_FALSE(cursor.accept(r,scope));
    cursor.expect(request,scope,1001); CHECK_FALSE(cursor.accept(r,scope));
    cursor.expire(1250); CHECK(cursor.pending.has_value()); cursor.expire(1251); CHECK_FALSE(cursor.pending);
}
TEST_CASE("M3 client response lock expires without granting authority and refusal releases only its lock") {
    gun::ClientStateLock lock; gun::sync::Snapshot synced;
    lock.lockState(gun::LockCondition::Melee,1000);
    CHECK_FALSE(lock.tickStateLock(1249,synced)); CHECK(lock.pendingNonShoot());
    CHECK(lock.tickStateLock(1250,synced)); CHECK_FALSE(lock.clientStateLock);
    synced.set({gun::sync::Key::MeleeCoolDown,int64_t{300}});
    lock.lockState(gun::LockCondition::Melee,1000); lock.tickStateLock(1001,synced);
    CHECK(lock.clientStateLock); CHECK_FALSE(gun::syncedShootPrecheck(synced));
}
TEST_CASE("M3 Java server gates exclude ADS sprint reload shoot charge policy") {
    CHECK(m::serverGate(true,false,true,false,false)==m::Reason::None);
    CHECK(m::serverGate(false,false,true,false,false)==m::Reason::Life);
    CHECK(m::serverGate(true,true,true,false,false)==m::Reason::Life);
    CHECK(m::serverGate(true,false,false,false,false)==m::Reason::Identity);
    CHECK(m::serverGate(true,false,true,true,false)==m::Reason::Drawing);
    CHECK(m::serverGate(true,false,true,false,true)==m::Reason::Bolting);
    CHECK(m::localGate(false,false,true,true,false));
    for (int v=0;v<5;++v) CHECK_FALSE(m::localGate(v==0,v==1,v!=2,v!=3,v==4));
}
TEST_CASE("M3 melee key defaults precise modifiers disabled corrupt and duplicate rejection") {
    gun::unload::KeyBinding unload;
    auto v=m::parseBinding("V",unload); REQUIRE(v); CHECK(v->matches('V',0)); CHECK_FALSE(v->matches('V',1));
    auto custom=m::parseBinding("Ctrl+Shift+U",unload); REQUIRE(custom); CHECK(custom->matches('U',6)); CHECK_FALSE(custom->matches('U',2));
    auto disabled=m::parseBinding("Disabled",unload); REQUIRE(disabled); CHECK_FALSE(disabled->matches('V',0));
    for (auto text:{"", "v", "Ctrl+Ctrl+V", "G", "Ctrl+H", "R", "Alt+R", "F13"}) CHECK_FALSE(m::parseBinding(text,unload));
    CHECK_FALSE(m::parseBinding("V",{'V',0}));
    CHECK(gun::unload::ordinaryReload('R',0,unload)); CHECK_FALSE(gun::unload::ordinaryReload('R',1,unload));
}
TEST_CASE("M3 input latch retains fast release and rejects repeats UI focus and old life") {
    m::InputLatch latch;
    latch.edge(true,true); latch.edge(true,true); CHECK(latch.take()); CHECK_FALSE(latch.take());
    latch.edge(true,true); CHECK_FALSE(latch.take());
    latch.edge(false,true); latch.edge(true,true); latch.edge(false,true); CHECK(latch.take());
    latch.edge(true,false); CHECK_FALSE(latch.take());
    latch.edge(true,true); CHECK_FALSE(latch.take());
    latch.clear(); latch.edge(true,true); CHECK(latch.take());
    latch.clear(); CHECK_FALSE(latch.take()); CHECK_FALSE(latch.down.load());
}
TEST_CASE("M3 production input dispatch precedes charge and motion uses target owner path") {
    auto source=[](char const* name) {
        std::ifstream in(std::filesystem::path(TACZ_PROJECT_DIR)/name);
        return std::string{std::istreambuf_iterator<char>(in),{}};
    };
    auto client=source("src-client/client/gameplay/ClientShooter.cpp");
    auto dispatch=client.find("bool choseMelee="); REQUIRE(dispatch!=std::string::npos);
    CHECK(dispatch<client.find("chargeInput(*gun",dispatch));
    CHECK(client.find("!meleeResponseLock() && !choseMelee",dispatch)!=std::string::npos);
    CHECK(client.find("meleeCursor.clear()")!=std::string::npos);
    auto native=source("src-server/server/Melee.cpp");
    CHECK(native.find("sendBulletMotion(*target,*velocity)")!=std::string::npos);
    CHECK(native.find("HurtParameters(false,false)")!=std::string::npos);
    CHECK(native.find("mInvulnerableTime")==std::string::npos);
    CHECK(native.find("bulletPassesThrough")==std::string::npos);
    auto motion=source("src-server/server/BulletKnockback.cpp");
    CHECK(motion.find("if (!target.isPlayer()) { target.lerpMotion(total); target.sendMotionPacketIfNeeded(); return; }")!=std::string::npos);
    CHECK(motion.find("motion.mRuntimeId=player.getRuntimeID()")!=std::string::npos);
    CHECK(motion.find("PlayerInputTick native{entity}")!=std::string::npos);
    CHECK(motion.find("if (ready()) player.sendNetworkPacket(*packet)")!=std::string::npos);
}
TEST_CASE("M3 multiple targets same cone side rear face large box and per target LOS") {
    auto a=action(); m::Box attacker{{-.3,0,-.3},{.3,1.8,.3}};
    int checks=0;
    for (double x:{-.1,0.,.1}) CHECK(m::hit(a,attacker,{0,1.62,0},0,0,{{x-.3,0,1.7},{x+.3,1.8,2.3}},{x,1.62,2},[&] { ++checks; return true; }));
    CHECK(checks==3);
    for (auto p:{glm::dvec3{0,1.62,-2},glm::dvec3{2,1.62,-1}})
        CHECK_FALSE(m::hit(a,attacker,{0,1.62,0},0,0,{{-3,0,-3},{3,2,3}},p,[] { return true; }));
    CHECK(m::hit(a,attacker,{0,1.62,0},0,0,{{-.3,0,-.1},{.3,2,.5}},{0,1.62,.2},[] { return true; }));
    CHECK(m::hit(a,attacker,{0,1.62,0},0,0,{{-2,0,1.8},{2,4,6}},{0,1.62,4},[] { return true; }));
    CHECK_FALSE(m::hit(a,attacker,{0,1.62,0},0,0,{{-.3,0,1},{.3,2,2}},{0,1.62,1.5},[] { return false; }));
}
TEST_CASE("M3 yaw knockback preserves resistance cap air and push before single normal hurt") {
    std::string order;
    CHECK(m::impact(2,[&] { order+='P'; },[&](float n) { order+='H'; CHECK(n==2); return true; })); CHECK(order=="PH");
    order.clear(); CHECK_FALSE(m::impact(0,[&] { order+='P'; },[&](float) { order+='H'; return true; })); CHECK(order=="P");
    CHECK(m::pushes(false,false)); CHECK_FALSE(m::pushes(true,false)); CHECK_FALSE(m::pushes(false,true));
    auto v=gun::bulletknockback::velocity({.2,.3,.4},1,.5,{0,-1},true); REQUIRE(v);
    CHECK(v->x==doctest::Approx(.1)); CHECK(v->y==doctest::Approx(.4)); CHECK(v->z==doctest::Approx(.7));
    v=gun::bulletknockback::velocity({.2,.3,.4},1,.5,{0,-1},false); REQUIRE(v); CHECK(v->y==doctest::Approx(.3));
    CHECK_FALSE(gun::bulletknockback::velocity({0,0,0},1,1,{0,-1},true));
}
