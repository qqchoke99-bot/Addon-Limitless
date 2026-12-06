#include <doctest/doctest.h>
#include "gun/UnloadIdentity.h"
#include "gun/UnloadKey.h"
#include "gun/UnloadProtocol.h"
#include "gun/ClientStateLock.h"
#include "debug/InventoryWatch.h"
#include <fstream>
#include <filesystem>
#include <iterator>

using namespace tacz;
namespace u=gun::unload;
namespace {
bool notify(u::SlotIdentity& identity,int slot,char const* reason="none",int expected=-1,
    unsigned depth=0,bool container=false,bool main=true,unsigned count=0) {
    return identity.notify(slot,main,container,expected,depth,reason,count);
}
std::string source(char const* file) {
    std::ifstream in(std::filesystem::path(TACZ_PROJECT_DIR)/file);
    return {std::istreambuf_iterator<char>(in),{}};
}
}
TEST_CASE("Unload replacement revision starts nonzero and sees same-tick A B A") {
    u::SlotIdentity state(7);
    auto before=state.replacement[0];
    REQUIRE(state.matches(7,0,before));
    CHECK_FALSE(notify(state,0)); CHECK_FALSE(notify(state,0));
    CHECK(state.replacement[0]==before+2);
    CHECK_FALSE(state.matches(7,0,before));
    CHECK(state.matches(7,1,1));
}
TEST_CASE("Unload exact-slot own writes preserve incarnation and count notifications") {
    for (auto reason:{"selected-commit","heat","give-ammo","ammo-extract","unload-gun-commit"}) {
        u::SlotIdentity state(7);
        CHECK(notify(state,0,reason,0,1,true));
        CHECK(state.matches(7,0,1)); CHECK(state.selfWrites==1);
    }
}
TEST_CASE("Unload unknown nested duplicate mismatched and new-instance writes fail closed") {
    for (auto reason:{"none","give-gun/new-instance","unload-return","unknown"}) {
        u::SlotIdentity state(7);
        CHECK_FALSE(notify(state,0,reason,0,1,true));
        CHECK_FALSE(state.matches(7,0,1));
    }
    for (int variant=0;variant<5;++variant) {
        u::SlotIdentity state(7);
        CHECK_FALSE(notify(state,0,"selected-commit",variant==0 ? 1 : 0,
            variant==1 ? 2 : 1,variant!=2,variant!=3,variant==4 ? 1 : 0));
        CHECK_FALSE(state.matches(7,0,1));
    }
    u::SlotIdentity reentrant(7); unsigned callbacks=0;
    CHECK(reentrant.notify(0,true,true,0,1,"selected-commit",callbacks));
    CHECK_FALSE(reentrant.notify(0,true,true,0,1,"selected-commit",callbacks));
    CHECK_FALSE(reentrant.matches(7,0,1)); // even equal-value nested replacement cannot retain old scope
    callbacks=std::numeric_limits<unsigned>::max();
    CHECK_FALSE(reentrant.notify(0,true,true,0,1,"selected-commit",callbacks));
    CHECK(callbacks==std::numeric_limits<unsigned>::max());
}
TEST_CASE("Unload overflow revokes binding rather than wrapping revision") {
    u::SlotIdentity state(7); state.replacement[0]=UINT64_MAX;
    CHECK_FALSE(notify(state,0)); CHECK(state.revoked); CHECK(state.replacement[0]==UINT64_MAX);
    CHECK_FALSE(state.matches(7,0,UINT64_MAX));
    u::SlotIdentity rebuilt(8); CHECK_FALSE(rebuilt.matches(7,0,1)); CHECK(rebuilt.matches(8,0,1));
}
TEST_CASE("Unload unknown-slot or foreign-thread notification revokes every slot") {
    for (int slot:{-1,256}) {
        u::SlotIdentity state(7); notify(state,slot);
        CHECK(state.revoked); CHECK_FALSE(state.matches(7,0,1));
    }
    u::SlotIdentity state(7); notify(state,3,"none",-1,0,false,false);
    CHECK(state.revoked); CHECK_FALSE(state.matches(7,0,1));
}
TEST_CASE("Unload life dimension world and container generations cannot inherit old revision") {
    for (uint64_t generation:{8,9,10,11}) {
        u::SlotIdentity state(generation);
        CHECK_FALSE(state.matches(7,0,1));
        CHECK(state.matches(generation,0,1));
    }
}
TEST_CASE("Unload checkpoint invalidation stops later effects without replay or rollback") {
    for (int invalidateAt=0;invalidateAt<4;++invalidateAt) {
        u::SlotIdentity state(7); u::Ledger ledger; ledger.bind(42,0,"tacz:ak47");
        u::Request request{42,1,0,"tacz:ak47"}; int script=0,returned=0,commit=0;
        auto execute=[&] {
            u::Result result{42,1,u::Status::Error,"tacz:ak47",{}};
            u::ExecutionGuard guard;
            for (int checkpoint=0;checkpoint<4;++checkpoint) {
                if (checkpoint==invalidateAt) notify(state,0);
                if (!guard.check(static_cast<u::Checkpoint>(checkpoint),[&] { return state.matches(7,0,1); })) {
                    CHECK_FALSE(guard.check(u::Checkpoint::Commit,[] { return true; }));
                    return result;
                }
                if (checkpoint==1) ++script;
                if (checkpoint==2) ++returned;
                if (checkpoint==3) ++commit;
            }
            return result;
        };
        auto first=ledger.handle(request,execute); REQUIRE(first);
        CHECK(ledger.handle(request,execute)==first);
        CHECK(script==(invalidateAt>1)); CHECK(returned==(invalidateAt>2)); CHECK(commit==0);
    }
}
TEST_CASE("Unload full 250ms lock blocks charge and cycles before and across ticks") {
    gun::ClientStateLock lock; gun::sync::Snapshot idle;
    for (auto key:{gun::sync::Key::ShootCoolDown,gun::sync::Key::DrawCoolDown,gun::sync::Key::MeleeCoolDown}) idle.set({key,int64_t{0}});
    lock.lockState(gun::LockCondition::Unload,1000);
    CHECK(lock.pendingNonShoot());
    for (int now:{1000,1001,1100,1249}) {
        CHECK_FALSE(lock.tickStateLock(now,idle)); CHECK(lock.clientStateLock); CHECK(lock.pendingNonShoot());
    }
    CHECK(lock.tickStateLock(1250,idle)); CHECK_FALSE(lock.clientStateLock);
    lock.lockState(gun::LockCondition::Unload,2000);
    idle.set({gun::sync::Key::ShootCoolDown,int64_t{100}});
    lock.tickStateLock(2250,idle); CHECK(lock.clientStateLock); // timeout cannot bypass synced cooldown
    lock.reset(); CHECK_FALSE(lock.clientStateLock);
}
TEST_CASE("Unload binding parsing canonicalizes modifiers and rejects malformed names") {
    for (auto name:{"Alt+R","Ctrl+Shift+U","Alt+Ctrl+F12","R","Space","Shift+1"}) {
        auto parsed=u::parseKey(name); REQUIRE(parsed); CHECK(u::parseKey(parsed->text())->text()==parsed->text());
    }
    for (auto name:{"","Alt","Alt+Alt+R","ctrl+R","Alt+r","Meta+R","F13","Alt++R","Ctrl+"}) CHECK_FALSE(u::parseKey(name));
    CHECK(u::parseKey("Alt+Ctrl+R")->text()=="Ctrl+Alt+R");
}
TEST_CASE("Unload Alt R and ordinary R are mutually exclusive for exact modifier sets") {
    u::KeyBinding binding;
    for (unsigned held=0;held<8;++held) {
        CHECK_FALSE((binding.matches('R',held) && u::ordinaryReload('R',held,binding)));
        if (held&u::Alt) CHECK_FALSE(u::ordinaryReload('R',held,binding));
    }
    CHECK(binding.matches('R',u::Alt)); CHECK(u::ordinaryReload('R',0,binding));
    binding=*u::parseKey("Ctrl+U");
    CHECK(binding.matches('U',u::Ctrl)); CHECK_FALSE(binding.matches('U',u::Ctrl|u::Shift));
    CHECK_FALSE(u::ordinaryReload('R',u::Alt,binding));
}
TEST_CASE("Unload success requires positive observed removal and revision two rejects revision one") {
    u::Result result{42,1,u::Status::Success,"tacz:ak47","tacz:ak47_display",0};
    CHECK_FALSE(u::valid(result)); result.removed=1; CHECK(u::valid(result));
    auto bytes=u::encode(result); bytes[0]=1; CHECK_FALSE(u::decodeResult(bytes));
    result.removed=uint64_t{INT32_MAX}+2; CHECK_FALSE(u::valid(result));
}
TEST_CASE("Unload constant storage notification hot path executes one million self writes") {
    u::SlotIdentity state(7);
    for (int n=0;n<1000000;++n) { unsigned count=0; state.notify(0,true,true,0,1,"selected-commit",count); }
    CHECK(state.selfWrites==1000000); CHECK(state.replacement[0]==1); CHECK_FALSE(state.revoked);
    auto adapter=source("src-server/server/InventoryWatch.cpp");
    auto callback=adapter.substr(adapter.find("void containerContentChanged"));
    auto fast=callback.substr(0,callback.find("if (!enabled) return;"));
    CHECK(fast.find("record(")==std::string::npos);
    CHECK(fast.find("itemFields")==std::string::npos);
    CHECK(fast.find("std::string")==std::string::npos);
}
