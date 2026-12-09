#include <doctest/doctest.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include "gun/UnloadAmmo.h"
#include "gun/UnloadEligibility.h"
#include "gun/SyncedShooterData.h"
#include "lua/GunLogic.h"
#include "pack/GunPackParser.h"

using namespace tacz;
namespace {
struct Source final : pack::PackSource {
    std::string label = "unload synthetic";
    std::string source;
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        return std::string_view("data/tacz/scripts/test.lua").starts_with(prefix)
            ? std::vector<std::string>{"data/tacz/scripts/test.lua"} : std::vector<std::string>{};
    }
    std::optional<std::string> read(std::string_view path) const override {
        if (path == "gunpack.meta.json") return R"({"namespace":"tacz"})";
        return path == "data/tacz/scripts/test.lua" ? std::optional{source} : std::nullopt;
    }
};
pack::GunPackRegistry registry(std::string text) {
    auto source = std::make_unique<Source>(); source->source = std::move(text);
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::move(source));
    pack::GunPackRegistry packs; packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {}); return packs;
}
void bind(lua::ScriptApi& api, pack::GunData const& data, int& calls, int& returned) {
    api.data = &data; api.gunId = {"tacz", "test"}; api.ammo = {5, true};
    api.unload = [&](lua::ScriptApi& a, int barrel, int amount) {
        ++calls;
        return gun::unloadAmmo(a.ammo, a.bolt(), barrel, amount, a.useInventoryAmmo(), a.needCheckAmmo,
            true, a.dummyAmmo, [&](int n) { returned += n; return n; });
    };
}
}

TEST_CASE("Unload eligibility matches Java script ID allow callback and feed matrix") {
    for (bool script : {false, true}) for (bool allow : {false, true}) for (bool callback : {false, true})
        for (bool infinite : {false, true}) for (auto feed : {pack::FeedType::Magazine, pack::FeedType::Inventory, pack::FeedType::Fuel}) {
            pack::GunData data; if (script) data.script = pack::ResourceId{"tacz", "test"};
            data.allowAmmoUnload = allow; data.reload.infinite = infinite; data.reload.type = feed;
            CHECK(gun::canUnloadAmmo(data, callback) == (!infinite && feed == pack::FeedType::Magazine && (!script || allow || callback)));
        }
    CHECK_FALSE(pack::parseGunData(pack::parseJsonText("{}")).allowAmmoUnload);
    CHECK(pack::parseGunData(pack::parseJsonText(R"({"allow_ammo_unload":true})")).allowAmmoUnload);
}

TEST_CASE("Unload callback capability requires an actual function not truthy values") {
    for (auto value : {"nil", "false", "true", "42", "{}", "'function'", "function(a) end"}) {
        auto packs = registry(std::string("return {unload_ammo=") + value + "}");
        lua::GunLogic logic(packs, [](auto const&) {});
        pack::GunData data; data.script = pack::ResourceId{"tacz", "test"};
        CHECK(logic.hasUnloadAmmoScript(data) == (std::string_view(value) == "function(a) end"));
        CHECK(logic.canUnloadAmmo(data) == logic.hasUnloadAmmoScript(data));
    }
}

TEST_CASE("Unload failed module retains configured script ID qualification") {
    for (auto text : {"error('load failure')", "return 42", "invalid lua !"}) {
        auto packs = registry(text); lua::GunLogic logic(packs, [](auto const&) {});
        pack::GunData data; data.script = pack::ResourceId{"tacz", "test"}; data.bolt = pack::Bolt::ClosedBolt;
        CHECK_FALSE(logic.canUnloadAmmo(data)); CHECK_FALSE(logic.hasUnloadAmmoScript(data));
        int calls = 0, returned = 0; lua::ScriptApi api; bind(api, data, calls, returned);
        CHECK_FALSE(logic.unloadAmmo(api)); CHECK(calls == 0); CHECK(api.ammo.magazine == 5);
        data.allowAmmoUnload = true;
        CHECK(logic.unloadAmmo(api)); CHECK(calls == 1); CHECK(returned == 6);
    }
}

TEST_CASE("Unload callback wins and its low-level API does not recursively dispatch") {
    auto packs = registry(R"(return {unload_ammo=function(a) assert(a:unloadAmmo(0,2)==2) end})");
    lua::GunLogic logic(packs, [](auto const&) {});
    pack::GunData data; data.script = pack::ResourceId{"tacz", "test"}; data.bolt = pack::Bolt::ClosedBolt;
    int calls = 0, returned = 0; lua::ScriptApi api; bind(api, data, calls, returned);
    CHECK(logic.unloadAmmo(api)); CHECK(calls == 1); CHECK(returned == 2); CHECK(api.ammo == gun::GunAmmo{3, true});
}

TEST_CASE("Unload callback error never replays default after partial committed settlement") {
    auto packs = registry(R"(return {unload_ammo=function(a) a:unloadAmmo(0,2); error('after return') end})");
    std::vector<std::string> warnings; lua::GunLogic logic(packs, [&](auto const& w) { warnings.push_back(w); });
    pack::GunData data; data.script = pack::ResourceId{"tacz", "test"}; data.allowAmmoUnload = true; data.bolt = pack::Bolt::ClosedBolt;
    int calls = 0, returned = 0; lua::ScriptApi api; bind(api, data, calls, returned);
    gun::GunAmmo stored = api.ammo;
    api.refresh = [&](lua::ScriptApi& a) { a.ammo = stored; };
    api.commit = [&](lua::ScriptApi const& a) { stored = a.ammo; };
    CHECK_FALSE(logic.unloadAmmo(api)); CHECK(calls == 1); CHECK(returned == 2);
    CHECK(stored == gun::GunAmmo{3, true}); CHECK(warnings.size() == 1);
}

TEST_CASE("Unload callback that does nothing does not trigger default") {
    auto packs = registry("return {unload_ammo=function(a) end}"); lua::GunLogic logic(packs, [](auto const&) {});
    pack::GunData data; data.script = pack::ResourceId{"tacz", "test"};
    int calls = 0, returned = 0; lua::ScriptApi api; bind(api, data, calls, returned);
    CHECK(logic.unloadAmmo(api)); CHECK(calls == 0); CHECK(returned == 0);
}

TEST_CASE("Unload malformed non-function callback errors rather than defaulting when allow is true") {
    auto packs = registry("return {unload_ammo=true}"); lua::GunLogic logic(packs, [](auto const&) {});
    pack::GunData data; data.script = pack::ResourceId{"tacz", "test"}; data.allowAmmoUnload = true;
    int calls = 0, returned = 0; lua::ScriptApi api; bind(api, data, calls, returned);
    CHECK_FALSE(logic.unloadAmmo(api)); CHECK(calls == 0); CHECK(returned == 0);
}

TEST_CASE("Unload absent callback uses default all magazine and chamber exactly once") {
    for (bool scripted : {false, true}) {
        auto packs = registry("return {}"); lua::GunLogic logic(packs, [](auto const&) {});
        pack::GunData data; if (scripted) data.script = pack::ResourceId{"tacz", "test"};
        data.allowAmmoUnload = true; data.bolt = pack::Bolt::ClosedBolt;
        int calls = 0, returned = 0; lua::ScriptApi api; bind(api, data, calls, returned);
        CHECK(logic.unloadAmmo(api)); CHECK(calls == 1); CHECK(returned == 6); CHECK(api.ammo == gun::GunAmmo{0, false});
    }
}

TEST_CASE("Unload default 1.2 M870 M1897 parameters and Taurus active refusal are read-only regressions") {
    auto root = std::filesystem::path(TACZ_PROJECT_DIR) / "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
    for (auto name : {"m870", "m1897", "taurus943"}) {
        std::ifstream file(root / (std::string("data/tacz/data/guns/") + name + "_data.json")); REQUIRE(file.good());
        std::string text{std::istreambuf_iterator<char>(file), {}};
        auto data = pack::parseGunData(pack::parseJsonText(text));
        REQUIRE(data.script);
        std::ifstream script(root / ("data/tacz/scripts/" + data.script->path + ".lua")); REQUIRE(script.good());
        auto packs = registry({std::istreambuf_iterator<char>(script), {}});
        data.script = pack::ResourceId{"tacz", "test"}; lua::GunLogic logic(packs, [](auto const&) {});
        bool taurus = std::string_view(name) == "taurus943";
        CHECK_FALSE(logic.hasUnloadAmmoScript(data)); CHECK(logic.canUnloadAmmo(data) == !taurus);
        if (!taurus) CHECK_FALSE(data.scriptParam.contains("unload_time"));
        int calls = 0, returned = 0; lua::ScriptApi api; bind(api, data, calls, returned);
        CHECK(logic.unloadAmmo(api) == !taurus); CHECK(calls == (taurus ? 0 : 1)); CHECK(returned == (taurus ? 0 : 6));
    }
}

TEST_CASE("Unload dummy at and near maximum truncates exactly as Java not leave loaded") {
    for (int reserve : {0, 99, 100, 101}) {
        gun::GunAmmo ammo{5, true}; std::optional<int> dummy = reserve;
        int n = gun::unloadAmmo(ammo, pack::Bolt::ClosedBolt, 1, -1, false, true, false, dummy,
            [](int) { FAIL("Dummy must never create items"); return 0; }, 100);
        CHECK(n == 6); CHECK(ammo == gun::GunAmmo{0, false}); CHECK(dummy == std::min(100, reserve + 6));
    }
}

TEST_CASE("Unload invalid ammo definition refuses whole gun only when physical return is needed") {
    for (bool needCheck : {false, true}) {
        gun::GunAmmo ammo{5, true}; std::optional<int> dummy; int calls = 0;
        CHECK(gun::unloadAmmo(ammo, pack::Bolt::ClosedBolt, 1, -1, false, needCheck, false, dummy,
            [&](int n) { ++calls; return n; }) == (needCheck ? 0 : 6));
        CHECK(calls == 0); CHECK(ammo == (needCheck ? gun::GunAmmo{5, true} : gun::GunAmmo{0, false}));
    }
}

TEST_CASE("Unload capability snapshot roundtrips without Lua and rejects revision 3") {
    gun::sync::Snapshot snapshot;
    snapshot.set({gun::sync::Key::HasUnloadAmmoScript, true}); snapshot.set({gun::sync::Key::CanUnloadAmmo, true});
    snapshot.set({gun::sync::Key::UnloadIdentity, int64_t{123}});
    auto bytes = gun::sync::encode(gun::sync::full(12, snapshot));
    auto decoded = gun::sync::decode(bytes); REQUIRE(decoded);
    gun::sync::EntityStore store; store.begin(1); REQUIRE(store.apply(1, decoded.message));
    CHECK(store.local(1, 12).hasUnloadAmmoScript()); CHECK(store.local(1, 12).canUnloadAmmo()); CHECK(store.local(1, 12).unloadIdentity() == 123);
    bytes[0] = 3; CHECK(gun::sync::decode(bytes).error == gun::sync::DecodeError::Revision);
    CHECK_FALSE(gun::sync::Snapshot{}.canUnloadAmmo());
}
