#include <doctest/doctest.h>

#include <filesystem>
#include <map>
#include <chrono>
#include <cmath>
#include <iostream>

#include "lua/AnimationStateMachine.h"
#include "pack/GunAnimations.h"
#include "pack/GunPackParser.h"
#include "model/WalkDistance.h"
#include "gun/DrawRules.h"

using namespace tacz;
namespace {
class ScriptSource final : public pack::PackSource {
public:
    std::string label = "animation script fixture";
    std::string source;
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        return prefix == "assets/" ? std::vector<std::string>{"assets/test/scripts/machine.lua"} : std::vector<std::string>{};
    }
    std::optional<std::string> read(std::string_view path) const override {
        if (path == "gunpack.meta.json") return R"({"namespace":"test"})";
        if (path == "assets/test/scripts/machine.lua") return source;
        return std::nullopt;
    }
};

pack::GunPackRegistry registryWith(std::string source) {
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    auto pack = std::make_unique<ScriptSource>();
    pack->source = std::move(source);
    sources.push_back(std::move(pack));
    pack::GunPackRegistry registry;
    registry.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    return registry;
}
animation::AnimationFile testClips() {
    return animation::parseAnimationFile(pack::parseJsonText(R"({"animations":{
      "static_idle":{"bones":{"root":{"scale":1}}},
      "draw":{"bones":{"root":{"scale":{"0":[2,2,2],"1":[2,2,2]}}}}
    }})"));
}
}

TEST_CASE("Animation VM: lifecycle, state entry/update/exit, nested triggers and root-table self") {
    auto packs = registryWith(R"(
        local a,b={},{}
        local M={counter=0}
        function M:initialize(c) c:ensureTrackLineSize(1); c:ensureTracksAmount(0,1); self.counter=1 end
        function M:states() assert(self.counter==1); return {a} end
        function a.entry(self,c) assert(self.counter==1); self.counter=2 end
        function a.update(self,c) c:trigger('advance') end
        function a.transition(self,c,input) if input=='advance' then assert(self.counter==2); return b end end
        function a.exit(self,c) self.counter=3 end
        function b.entry(self,c) assert(self.counter==3); c:runAnimation('draw',0,false,PLAY_ONCE_STOP,0) end
        function M:exit(c) self.counter=4 end
        function b.exit(self,c) assert(self.counter==4); c:setShouldHideCrossHair(true) end
        return M
    )");
    auto clips = testClips();
    lua::AnimationContext ctx;
    lua::AnimationStateMachine m(packs, clips, {"test","machine"}, ctx);
    REQUIRE(m.initialize(0));
    m.update(.1);
    CHECK(m.healthy());
    CHECK(m.controller().info(0).name == "draw");
    m.exit();
    CHECK(ctx.hideCrossHair);
}

TEST_CASE("Animation VM: charge inputs expose changing synchronized amounts and mode thresholds") {
    auto packs = registryWith(R"(
        local s={}
        local M={}
        function M:initialize(c) end
        function M:states() return {s} end
        function s.update(self,c)
            assert(c:getMaxCharge()==2)
            assert(c:getChargeThreshold()==0.5)
            if c:isCharging() then assert(c:getChargeProgress()==0.75)
            else assert(c:getChargeProgress()==0) end
        end
        return M
    )");
    auto clips = testClips();
    lua::AnimationContext ctx;
    ctx.maxCharge = 2; ctx.chargeThreshold = .5f;
    lua::AnimationStateMachine m(packs, clips, {"test","machine"}, ctx);
    REQUIRE(m.initialize(0));
    m.update(.05); CHECK(m.healthy());
    ctx.charging = true; ctx.chargeProgress = .75f;
    m.update(.1); CHECK(m.healthy());
    ctx.charging = false; ctx.chargeProgress = 0;
    m.update(.15); CHECK(m.healthy());
}

TEST_CASE("Animation VM: tick movement classification follows TickAnimationEvent") {
    lua::AnimationContext ctx;
    ctx.sprinting = true;
    CHECK(lua::movementInput(ctx) == "idle"); // missing input always idles
    ctx.inputAvailable = true;
    CHECK(lua::movementInput(ctx) == "run");
    ctx.movingSlowly = true;
    CHECK(lua::movementInput(ctx) == "idle");
    ctx.sprinting = false;
    ctx.movingSlowly = false;
    ctx.moveMagnitude = .01f;
    CHECK(lua::movementInput(ctx) == "idle");
    ctx.moveMagnitude = .02f;
    CHECK(lua::movementInput(ctx) == "walk");
    ctx.inputUp = ctx.inputDown = true;
    ctx.moveMagnitude = 0;
    CHECK(lua::movementInput(ctx) == "idle"); // opposed keys are not movement
}

TEST_CASE("Animation VM: owned crawl snapshot drives Lua branch and slow movement without slide") {
    // A real state update calls the true/false branch; no game engine required.
    auto packs=registryWith(R"(
        local s={}
        function s.update(self,c)
          if c:isCrawl() then c:setShouldHideCrossHair(true)
          else c:setShouldHideCrossHair(false) end
          assert(c:shouldSlide()==c:isCrouching())
        end
        return {initialize=function(self,c) end,states=function(self) return {s} end}
    )");
    auto clips=testClips();
    lua::AnimationContext live;
    live.inputAvailable=live.sprinting=true; live.moveMagnitude=1;
    auto ctx=live;
    lua::AnimationStateMachine m(packs,clips,{"test","machine"},ctx);
    REQUIRE(m.initialize(0));
    m.update(.1); CHECK_FALSE(ctx.hideCrossHair); CHECK(m.healthy());
    ctx.crawling=true;
    m.update(.2); CHECK(ctx.hideCrossHair); CHECK(m.healthy());
    CHECK(lua::movementInput(ctx)=="idle");
    CHECK_FALSE(ctx.crouching); // crawl alone never enables shouldSlide
    live.crawling=false; // changing the producer cannot mutate the owned snapshot
    m.update(.3); CHECK(ctx.hideCrossHair); CHECK(m.healthy());
    ctx=live;
    m.update(.4); CHECK_FALSE(ctx.hideCrossHair); CHECK(m.healthy());
    CHECK(lua::movementInput(ctx)=="run");
    ctx.crouching=ctx.movingSlowly=true;
    m.update(.5); CHECK(m.healthy());
    CHECK(lua::movementInput(ctx)=="idle");
}

TEST_CASE("Animation VM: stopping native sprint leaves run before the recovered shot") {
    // Built-in Java state machine, synthetic clips/context only; no external pack.
    pack::GunPackRegistry packs;
    packs.load({}, [](auto const&) {}, [](auto const&) {});
    nlohmann::json animations = nlohmann::json::object();
    for (auto name : {"static_idle", "idle", "run_start", "run", "run_end", "walk_forward", "shoot"}) {
        animations[name] = {{"animation_length", .1}, {"bones", {{"root", {{"position", {0, 0, 0}}}}}}};
    }
    auto clips = animation::parseAnimationFile({{"animations", animations}});
    lua::AnimationContext ctx;
    ctx.ammo = ctx.maxAmmo = 30;
    ctx.barrel = ctx.onGround = ctx.inputAvailable = ctx.inputUp = ctx.sprinting = true;
    ctx.moveMagnitude = 1;
    lua::AnimationStateMachine m(packs, clips, {"tacz", "default_state_machine"}, ctx);
    REQUIRE(m.initialize(0));
    auto& controller = m.controller();
    auto movement = controller.getTrack(2, 0);
    REQUIRE(m.trigger(std::string(lua::movementInput(ctx))));
    m.update(.2); m.update(.3);
    CHECK(controller.info(movement).name == "run");
    // SprintTime is intentionally NOT an animation input: native sprint stops
    // immediately, while authoritative recovery may still be positive.
    ctx.sprinting = false;
    m.setTime(.31);
    REQUIRE(m.trigger(std::string(lua::movementInput(ctx))));
    CHECK(controller.info(movement).name == "run_end");
    m.update(.5); m.update(.6);
    CHECK(controller.info(movement).name == "walk_forward");
    REQUIRE(m.trigger("shoot"));
    CHECK(controller.info(controller.getTrack(1, 0)).name == "shoot");
    CHECK(controller.info(movement).name != "run");
    CHECK(m.healthy());
}

TEST_CASE("Animation VM: LuaJ compatibility, sandbox and neutral context API") {
    auto packs = registryWith(R"(
        return { initialize=function(self,c)
            assert(io==nil and os==nil and debug==nil and dofile==nil and loadfile==nil)
            assert(package.loadlib==nil and package.path=='' and package.cpath=='')
            assert(string.dump==nil and #package.searchers==1)
            assert(not pcall(require,'os'))
            assert(load(string.char(27)..'Lua')==nil)
            assert(unpack({7,8})==7 and math.pow(2,3)==8 and tostring(2/2)=='1')
            assert(bit32.bnot(0)==4294967295 and bit32.arshift(0x80000000,1)==0xc0000000)
            assert(PLAY_ONCE_HOLD==0 and PLAY_ONCE_STOP==1 and LOOP==2 and INPUT_BOLT=='blot')
            assert(AUTO==0 and SEMI==1 and BURST==2 and NOT_RELOADING==0 and TACTICAL_RELOAD_FINISHING==4)
            assert(not c:isAiming() and c:getAimingProgress()==0 and not c:isCrawl() and c:shouldSlide())
            assert(not c:isOverHeat() and c:getHeatProgress()==0 and not c:isCharging())
            assert(c:getChargeProgress()==0 and c:getMaxCharge()==0 and c:getChargeThreshold()==0)
            assert(c:getAttachment('SCOPE')=='tacz:empty')
            assert(c:isInputJumping() and c:isCrouching() and c:isOnGround())
            c:anchorWalkDist(); assert(c:getWalkDist()==0)
            assert(c:getStateMachineParams().test==42)
            c:adjustClientShootInterval(-1.9)
            c:popShellFrom(2)
            c:setShouldHideCrossHair(true)
        end }
    )");
    auto clips = testClips();
    lua::AnimationContext ctx;
    ctx.inputJumping = ctx.crouching = ctx.onGround = true;
    ctx.params["test"] = 42;
    ctx.walkDist = 10;
    int64_t delta = 0;
    ctx.adjustShootInterval = [&](int64_t d) { delta = d; };
    std::vector<std::string> warnings;
    lua::AnimationStateMachine m(packs, clips, {"test","machine"}, ctx, [&](auto const& w) { warnings.push_back(w); });
    REQUIRE(m.initialize(0));
    CHECK(warnings.empty());
    CHECK(ctx.hideCrossHair);
    CHECK(ctx.walkAnchor == 10);
    CHECK(ctx.shells == std::vector<int>{2});
    CHECK(delta == -1);
}

TEST_CASE("Animation VM exposes real overheat and clamped heat progress") {
    auto packs = registryWith(R"(return {initialize=function(self,c)
        assert(c:isOverHeat() and c:getHeatProgress()==1)
    end})");
    auto clips=testClips(); lua::AnimationContext ctx; ctx.overHeat=true; ctx.heatProgress=1.5f;
    lua::AnimationStateMachine machine(packs,clips,{"test","machine"},ctx);
    CHECK(machine.initialize(0)); CHECK(machine.healthy());
}

TEST_CASE("Animation VM: read-only typed NBT accessor") {
    auto packs = registryWith(R"(
        return {initialize=function(self,c)
            local n=c:getNbtAccessor()
            assert(n:contains('GunCurrentAmmoCount',3) and n:contains('GunCurrentAmmoCount',99))
            assert(not n:contains('GunCurrentAmmoCount',8) and not n:contains('missing'))
            assert(n:getInt('GunCurrentAmmoCount')==29 and n:getDouble('GunCurrentAmmoCount')==29)
            assert(n:getString('GunId')=='tacz:ak47' and n:getString('missing')=='')
            assert(n:getCompound('missing')==nil and n:getCompound('nested'):getFloat('x')==1.5)
            assert(n.putInt==nil and n.putString==nil)
        end}
    )");
    auto clips = testClips();
    lua::AnimationContext ctx;
    ctx.readNbt = [](auto const& path, std::string const& key, int mode) -> nlohmann::json {
        if (path.empty() && key == "GunCurrentAmmoCount") return mode == 0 ? 3 : 29;
        if (path.empty() && key == "GunId") return mode == 0 ? nlohmann::json(8) : nlohmann::json("tacz:ak47");
        if (path.empty() && key == "nested" && mode == 0) return 10;
        if (path == std::vector<std::string>{"nested"} && key == "x") return mode == 0 ? 5.0 : 1.5;
        return {};
    };
    lua::AnimationStateMachine m(packs, clips, {"test","machine"}, ctx);
    CHECK(m.initialize(0));
}

TEST_CASE("Animation VM: callbacks are captured on state construction, not looked up each frame") {
    auto packs = registryWith(R"(
        local s={}
        function s.entry(self,c) s.update=function() error('must not replace captured update') end end
        function s.update(self,c) c:setShouldHideCrossHair(true) end
        return {states=function() return {s} end}
    )");
    auto clips = testClips();
    lua::AnimationContext ctx;
    lua::AnimationStateMachine m(packs, clips, {"test","machine"}, ctx);
    REQUIRE(m.initialize(0));
    m.update(.1);
    CHECK(m.healthy());
    CHECK(ctx.hideCrossHair);
}

TEST_CASE("Animation VM: syntax/runtime/runaway errors fall back without escaping") {
    for (std::string source : {"not valid lua", "return { initialize=function() error('broken pack') end }",
                              "return { initialize=function() while true do end end }",
                              "return { initialize=function(self,c) c:adjustClientShootInterval(9e18); c:adjustClientShootInterval(9e18) end }",
                              "return { states=function() return {{update=function() while true do end end}} end }"}) {
        auto packs = registryWith(source);
        auto clips = testClips();
        lua::AnimationContext ctx;
        std::vector<std::string> warnings;
        lua::AnimationStateMachine m(packs, clips, {"test","machine"}, ctx, [&](auto const& w) { warnings.push_back(w); });
        m.initialize(0);
        auto p = m.update(.1);
        CHECK_FALSE(m.healthy());
        REQUIRE(warnings.size() == 1);
        CHECK(warnings[0].find("test:machine") != std::string::npos);
        CHECK(m.controller().info(0).name == "static_idle");
        CHECK(p.at("root").scale->x == 1);
        CHECK_FALSE(m.trigger("shoot"));
    }
}

TEST_CASE("Animation VM: debug override completes and returns to the live state machine") {
    auto packs = registryWith(R"(return {
      initialize=function(self,c) c:ensureTrackLineSize(1); c:ensureTracksAmount(0,1); c:runAnimation('static_idle',0,false,LOOP,0) end
    })");
    auto clips = testClips();
    lua::AnimationContext ctx;
    lua::AnimationStateMachine m(packs, clips, {"test","machine"}, ctx);
    REQUIRE(m.initialize(0));
    CHECK_FALSE(m.playDebug("missing",0));
    REQUIRE(m.playDebug("draw",0));
    CHECK(m.update(.5).at("root").scale->x == 2);
    m.update(1.1);
    CHECK(m.update(1.2).at("root").scale->x == 1);
    CHECK(m.controller().info(0).name == "static_idle");
}

#ifdef TACZ_DEFAULT_PACK_DIR
TEST_CASE("Animation VM: default and AK47 crouch cant follows gun data and exits for ADS reload and handoff") {
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    auto gun = packs.gun({"tacz","ak47"});
    auto disabledGun = packs.gun({"tacz","m249"});
    REQUIRE(gun);
    REQUIRE(disabledGun);
    REQUIRE(gun->data.canSlide);
    REQUIRE_FALSE(disabledGun->data.canSlide);
    auto display = packs.gunDisplay(*gun->index.display);
    REQUIRE(display);
    auto clips = pack::loadGunAnimations(packs, *display);
    for (auto name : {"slide", "slide_idle", "slide_back"}) REQUIRE(clips.contains(name));
    for (auto script : {"default_state_machine", "ak47_state_machine"}) {
        CAPTURE(script);
        lua::AnimationContext ctx;
        ctx.ammo = ctx.maxAmmo = 30;
        ctx.barrel = ctx.onGround = ctx.ammoToConsume = true;
        ctx.canSlide = gun->data.canSlide;
        ctx.putAwayTime = .57f;
        lua::AnimationStateMachine m(packs, clips, {"tacz",script}, ctx);
        REQUIRE(m.initialize(0));
        REQUIRE(m.trigger("draw"));
        auto& controller = m.controller();
        auto slide = controller.getTrack(2,1), main = controller.getTrack(0,9);
        double now = 0;
        auto tick = [&] {
            now += .05;
            ctx.timestamp = static_cast<int64_t>(now * 1000);
            m.setTime(now);
            REQUIRE(m.trigger("idle")); // crouching still receives the Java idle movement input
            return m.update(now);
        };
        auto advance = [&](int ticks) {
            animation::Pose pose;
            for (int i = 0; i < ticks; ++i) pose = tick();
            return pose;
        };
        advance(60);
        CHECK(controller.info(main).stopped);
        CHECK(controller.info(slide).name.empty()); // standing never enters
        ctx.crouching = true;
        ctx.canSlide = disabledGun->data.canSlide;
        advance(2);
        CHECK(controller.info(slide).name.empty()); // gun disallows cant even while crouched
        ctx.canSlide = gun->data.canSlide;
        tick();
        CHECK(controller.info(slide).name == "slide");
        auto canted = advance(40);
        CHECK(controller.info(slide).name == "slide_idle");
        REQUIRE(canted.at("root").rotation);
        CHECK(std::abs(canted.at("root").rotation->z) > .5f); // actual fallback root pose is consumed
        ctx.crouching = false;
        tick();
        CHECK(controller.info(slide).name == "slide_back");
        auto standing = advance(40);
        REQUIRE(standing.at("root").rotation);
        CHECK(std::abs(standing.at("root").rotation->z) < .1f);
        ctx.crouching = true;
        advance(40);
        CHECK(controller.info(slide).name == "slide_idle");
        ctx.aiming = true; // isAiming gates immediately, before full ADS progress
        ctx.aimingProgress = .1f;
        tick();
        CHECK(controller.info(slide).name == "slide_back");
        advance(40);
        CHECK(controller.info(slide).name == "slide_back");
        ctx.aiming = false;
        ctx.aimingProgress = 0;
        advance(40);
        CHECK(controller.info(slide).name == "slide_idle");
        REQUIRE(m.trigger("reload"));
        CHECK_FALSE(controller.info(main).stopped);
        CHECK(controller.info(slide).name == "slide_back");
        tick();
        CHECK(controller.info(slide).name == "slide_back");
        advance(100);
        CHECK(controller.info(main).stopped);
        CHECK(controller.info(slide).name == "slide_idle"); // still crouched: return after reload
        REQUIRE(m.trigger("put_away"));
        CHECK(controller.info(main).name == "put_away");
        CHECK(controller.info(slide).name == "slide_back");
        m.exit();
        now += .1;
        m.update(now);
        CHECK(controller.info(main).name == "put_away");
        CHECK(m.healthy());

        // reveal() replaces Session/context/controller; a new disabled gun must not inherit the old pose.
        lua::AnimationContext next;
        next.crouching = true;
        next.canSlide = disabledGun->data.canSlide;
        next.ammo = next.maxAmmo = 30;
        next.barrel = true;
        lua::AnimationStateMachine replacement(packs, clips, {"tacz",script}, next);
        REQUIRE(replacement.initialize(now));
        REQUIRE(replacement.trigger("draw"));
        replacement.update(now + 3);
        replacement.setTime(now + 3.05);
        REQUIRE(replacement.trigger("idle"));
        replacement.update(now + 3.05);
        CHECK(replacement.controller().info(replacement.controller().getTrack(2,1)).name.empty());
        CHECK(replacement.healthy());
    }
}

TEST_CASE("Animation VM: Java-distance walk and sprint phase rates at 30, 60 and 144 FPS") {
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    auto display = packs.gunDisplay({"tacz","ak47_display"});
    REQUIRE(display);
    auto clips = pack::loadGunAnimations(packs, *display);
    for (int fps : {30, 60, 144}) for (bool sprint : {false, true}) {
        CAPTURE(fps);
        CAPTURE(sprint);
        lua::AnimationContext ctx;
        ctx.ammo = ctx.maxAmmo = 30;
        ctx.barrel = ctx.onGround = ctx.ammoToConsume = ctx.inputAvailable = ctx.inputUp = true;
        ctx.moveMagnitude = 1;
        ctx.sprinting = sprint;
        lua::AnimationStateMachine m(packs, clips, {"tacz","ak47_state_machine"}, ctx);
        REQUIRE(m.initialize(0));
        REQUIRE(m.trigger("draw"));
        animation::WalkDistance walk;
        int tick = 0;
        double speed = sprint ? 5.612 : 4.317;
        double previousPhase = 0, cycles = 0, seconds = 0;
        bool measured = false;
        for (int frame = 0; frame <= fps * 8; ++frame) {
            double now = frame / static_cast<double>(fps);
            int targetTick = static_cast<int>(now * 20 + 1e-6);
            ctx.timestamp = static_cast<int64_t>(now * 1000);
            m.setTime(now);
            while (tick < targetTick) {
                ++tick;
                walk.tick(speed / 20);
                ctx.walkDist = walk.predicted(0);
                m.trigger(std::string(lua::movementInput(ctx)));
            }
            ctx.walkDist = walk.predicted(static_cast<float>(now * 20 - targetTick));
            m.update(now);
            auto track = m.controller().info(m.controller().getTrack(2,0));
            if (now < 4) continue; // draw/run_start/cross-fade must finish first
            REQUIRE(track.name == (sprint ? "run" : "walk_forward"));
            double phase = track.progress / clips.at(track.name).duration;
            if (measured) {
                double delta = phase - previousPhase;
                if (delta < -.5) delta += 1;
                cycles += delta;
                seconds += 1.0 / fps;
            }
            measured = true;
            previousPhase = phase;
        }
        CHECK(cycles / seconds == doctest::Approx(speed * .3).epsilon(.001));
        CHECK(m.healthy());
    }
}

TEST_CASE("Animation VM: retained AK47 controller continues put-away after exit until latest-target handoff") {
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    auto display = packs.gunDisplay({"tacz","ak47_display"});
    REQUIRE(display);
    auto clips = pack::loadGunAnimations(packs, *display);
    lua::AnimationContext ctx;
    ctx.ammo = ctx.maxAmmo = 30; ctx.barrel = ctx.onGround = true; ctx.putAwayTime = .57f;
    lua::AnimationStateMachine m(packs, clips, {"tacz","ak47_state_machine"}, ctx);
    REQUIRE(m.initialize(0));
    REQUIRE(m.trigger("draw"));
    m.update(1); m.update(2);
    gun::HandSwitch hand;
    gun::HandSelection ak{pack::ResourceId{"tacz","ak47"},0};
    hand.select(ak, 0, 0, 400);
    REQUIRE(hand.select({std::nullopt,1}, 2000, gun::animationMillis(ctx.putAwayTime), 0) == gun::HandSwitch::Event::PutAway);
    m.setTime(2);
    REQUIRE(m.trigger("put_away"));
    m.exit();
    auto main = m.controller().getTrack(0,9);
    double start = m.controller().info(main).progress;
    m.update(2.1);
    CHECK(m.controller().info(main).name == "put_away");
    CHECK(m.controller().info(main).progress > start);
    hand.select({pack::ResourceId{"tacz","m4a1"},2}, 2200, 570, 500);
    hand.select(ak, 2300, 570, 400);
    CHECK(hand.revealAt == 2620);
    CHECK(hand.visible == ak);
    CHECK(hand.advance(2619) == gun::HandSwitch::Event::None);
    m.update(2.619);
    CHECK(m.controller().info(main).holding);
    CHECK(m.healthy());
    CHECK(hand.advance(2620) == gun::HandSwitch::Event::Reveal);
    CHECK(hand.visible == ak);
    CHECK(hand.drawUntil == 3020);
}

TEST_CASE("Animation VM: real default and AK47 draw idle shoot reload inspect walk run sequence") {
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    auto display = packs.gunDisplay({"tacz","ak47_display"});
    REQUIRE(display);
    auto clips = pack::loadGunAnimations(packs, *display);
    for (auto name : {"idle","walk_forward","walk_backward","walk_sideway","run_start","run","run_end"}) REQUIRE(clips.contains(name));
    for (auto script : {"default_state_machine", "ak47_state_machine"}) {
        CAPTURE(script);
        lua::AnimationContext ctx;
        ctx.ammo = ctx.maxAmmo = 30; ctx.barrel = ctx.ammoToConsume = ctx.onGround = true;
        ctx.shootInterval = 100;
        std::vector<std::string> warnings;
        lua::AnimationStateMachine m(packs, clips, {"tacz",script}, ctx, [&](auto const& w) { warnings.push_back(w); });
        REQUIRE(m.initialize(0));
        auto& controller = m.controller();
        auto main = controller.getTrack(0,9), movement = controller.getTrack(2,0);
        REQUIRE(m.trigger("draw"));
        CHECK(controller.info(main).name == "draw");
        for (int i = 0; i <= 120; ++i) m.update(i / 60.0);
        CHECK(controller.info(main).stopped);
        CHECK(controller.info(movement).name == "idle");
        m.setTime(2);
        REQUIRE(m.trigger("shoot"));
        auto kick = controller.getTrack(1,0);
        CHECK(controller.info(kick).name == "shoot");
        CHECK(ctx.shells == std::vector<int>{0});
        m.setTime(2.1);
        REQUIRE(m.trigger("shoot"));
        CHECK(controller.getTrack(1,1) != -1); // no restart: overlapping additive kick runners
        ctx.ammo = 0; ctx.barrel = false;
        m.setTime(2.2); REQUIRE(m.trigger("reload"));
        CHECK(controller.info(main).name == "reload_empty");
        ctx.reloadState = 1;
        for (int i = 133; i <= 420; ++i) m.update(i / 60.0);
        CHECK(controller.info(main).stopped);
        ctx.ammo = 30; ctx.barrel = true; ctx.reloadState = 0;
        REQUIRE(m.trigger("idle"));
        REQUIRE(m.trigger("inspect"));
        CHECK(controller.info(main).name == "inspect");
        CHECK(ctx.hideCrossHair);
        for (int i = 421; i <= 1200; ++i) m.update(i / 60.0);
        CHECK_FALSE(ctx.hideCrossHair);
        CHECK(controller.info(main).stopped);
        ctx.inputUp = true;
        REQUIRE(m.trigger("walk"));
        m.update(20.01);
        CHECK(controller.info(movement).name == "walk_forward");
        ctx.walkDist = .5;
        m.update(20.02);
        CHECK(controller.info(movement).progress > 0);
        ctx.sprinting = true;
        REQUIRE(m.trigger("run"));
        CHECK(controller.info(movement).name == "run_start");
        for (int i = 1202; i <= 1320; ++i) { ctx.walkDist += .03f; ctx.timestamp = i*1000/60; m.update(i/60.0); }
        CHECK(controller.info(movement).name == "run");
        REQUIRE(m.trigger("idle"));
        CHECK(controller.info(movement).name == "run_end");
        m.update(24); m.update(24.01);
        CHECK(controller.info(movement).name == "idle");
        if (std::string(script) == "ak47_state_machine") {
            ctx.fireMode = 1;
            m.update(24.02);
            CHECK(controller.info(controller.getTrack(0,17)).name == "switch_semi");
        }
        ctx.putAwayTime = .4f;
        REQUIRE(m.trigger("put_away"));
        CHECK(controller.info(main).name == "put_away");
        m.exit();
        CHECK(m.healthy());
        CHECK(warnings.empty());
    }
}

TEST_CASE("Animation VM: default and AK47 consume real ADS context for aim start loop end and aiming walk") {
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    auto display = packs.gunDisplay({"tacz","ak47_display"});
    REQUIRE(display);
    auto clips = pack::loadGunAnimations(packs, *display);
    REQUIRE(clips.contains("walk_aiming"));
    // The bundled AK47 has no aim_start/aim/aim_end prototypes. TACZ allows pack authors
    // to provide them; test those optional state-machine branches without inventing
    // animations in the shipped gun pack. Physical ADS comes from the view-node blend.
    auto optionalAds = animation::parseAnimationFile(pack::parseJsonText(R"({"animations":{
        "aim_start":{"animation_length":0.1,"bones":{"root":{"scale":1}}},
        "aim":{"animation_length":0.1,"bones":{"root":{"scale":1}}},
        "aim_end":{"animation_length":0.1,"bones":{"root":{"scale":1}}}
    }})"));
    clips.merge(optionalAds);
    for (auto script : {"default_state_machine", "ak47_state_machine"}) {
        CAPTURE(script);
        lua::AnimationContext ctx;
        ctx.ammo = ctx.maxAmmo = 30; ctx.barrel = ctx.onGround = true;
        std::vector<std::string> warnings;
        lua::AnimationStateMachine m(packs, clips, {"tacz",script}, ctx, [&](auto const& w) { warnings.push_back(w); });
        REQUIRE(m.initialize(0));
        REQUIRE(m.trigger("draw"));
        for (int i = 0; i <= 120; ++i) m.update(i/60.0);
        auto ads = m.controller().getTrack(0,8), movement = m.controller().getTrack(2,0);
        ctx.aiming = true; ctx.aimingProgress = .25f;
        m.update(2.01);
        CHECK(m.controller().info(ads).name == "aim_start");
        ctx.aimingProgress = 1;
        for (int i = 122; i <= 300; ++i) m.update(i/60.0);
        CHECK(m.controller().info(ads).name == "aim");
        ctx.inputUp = true;
        REQUIRE(m.trigger("walk"));
        m.update(5.001);
        CHECK(m.controller().info(movement).name == "walk_aiming");
        ctx.aiming = false; ctx.aimingProgress = .75f;
        m.update(5.01);
        CHECK(m.controller().info(ads).name == "aim_end");
        CHECK(m.healthy());
        CHECK(warnings.empty());
    }
}

TEST_CASE("Animation VM: all real default-pack gun state machines initialize and accept action inputs") {
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    size_t checked = 0;
    for (auto const& [id, gun] : packs.guns()) {
        if (!gun.index.display) continue;
        auto display = packs.gunDisplay(*gun.index.display);
        if (!display) continue;
        CAPTURE(id.toString());
        auto clips = pack::loadGunAnimations(packs, *display);
        lua::AnimationContext ctx;
        ctx.ammo = ctx.maxAmmo = gun.data.ammoAmount;
        ctx.barrel = ctx.onGround = ctx.ammoToConsume = true;
        ctx.shootInterval = 100;
        ctx.params = display->stateMachineParam;
        std::vector<std::string> warnings;
        lua::AnimationStateMachine m(packs, clips, display->stateMachine.value_or(pack::ResourceId{"tacz","default_state_machine"}),
            ctx, [&](auto const& w) { warnings.push_back(w); });
        REQUIRE(m.initialize(0));
        REQUIRE(m.trigger("draw"));
        m.update(.1); m.update(2); m.update(2.01);
        REQUIRE(m.trigger("shoot"));
        m.update(2.1);
        ctx.barrel = false; ctx.ammo = 0; ctx.reloadState = 1;
        REQUIRE(m.trigger("reload"));
        m.update(2.2); m.update(10);
        REQUIRE(m.trigger("cancel_reload"));
        ctx.reloadState = 0; ctx.ammo = ctx.maxAmmo; ctx.barrel = true;
        REQUIRE(m.trigger("inspect"));
        m.update(10.1); m.update(20); m.update(20.01);
        ctx.inputUp = true;
        REQUIRE(m.trigger("walk")); m.update(20.1);
        REQUIRE(m.trigger("run")); m.update(20.2); m.update(21); m.update(21.1);
        CHECK(m.healthy());
        for (auto const& w : warnings) MESSAGE(w);
        CHECK(warnings.empty());
        ++checked;
    }
    CHECK(checked == 54);
}

TEST_CASE("Animation VM: real AK47 frame update cost") {
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    auto display = packs.gunDisplay({"tacz","ak47_display"});
    REQUIRE(display);
    auto clips = pack::loadGunAnimations(packs, *display);
    lua::AnimationContext ctx;
    ctx.ammo = ctx.maxAmmo = 30; ctx.barrel = ctx.onGround = true;
    lua::AnimationStateMachine m(packs, clips, {"tacz","ak47_state_machine"}, ctx);
    REQUIRE(m.initialize(0));
    REQUIRE(m.trigger("draw"));
    size_t bones = 0;
    auto start = std::chrono::steady_clock::now();
    for (int frame = 0; frame < 600; ++frame) {
        ctx.timestamp = frame*1000/60;
        ctx.walkDist += .02f;
        m.setTime(frame/60.0);
        if (frame % 6 == 0) m.trigger("shoot");
        if (frame % 3 == 0) m.trigger("walk");
        ctx.inputUp = true;
        bones += m.update(frame/60.0).size();
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-start).count();
    CHECK(m.healthy());
    CHECK(bones > 0);
    std::cout << "[anim benchmark] AK47 Lua+controller: " << ms/600 << " ms/frame (100 shots, no Minecraft/bake/GPU)\n";
}
#endif
