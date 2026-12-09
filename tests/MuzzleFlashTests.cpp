#include <doctest/doctest.h>
#include <limits>
#include "model/MuzzleFlash.h"
#include "model/RigidGunModel.h"
#include "model/GunModelRules.h"
#include "pack/MuzzleAssets.h"
#include "pack/GunPackParser.h"

using namespace tacz;
namespace {
void near(glm::mat4 const& a,glm::mat4 const& b) {
    for (int c=0;c<4;++c) for (int r=0;r<4;++r) CHECK(a[c][r]==doctest::Approx(b[c][r]).epsilon(1e-5));
}
class Source final: public pack::PackSource {
public:
    std::string label="synthetic muzzle fixture";
    std::map<std::string,std::string> files;
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> out;
        for (auto const& [path,text]:files) if (path.starts_with(prefix)) out.push_back(path);
        return out;
    }
    std::optional<std::string> read(std::string_view path) const override {
        if (path=="gunpack.meta.json") return R"({"namespace":"fixture"})";
        auto it=files.find(std::string(path)); return it==files.end() ? std::nullopt : std::optional(it->second);
    }
};
pack::GunPackRegistry assets(bool png) {
    auto source=std::make_unique<Source>();
    source->files={
        {"data/fixture/index/guns/tool.json",R"({"name":"tool","type":"rifle","display":"fixture:tool","data":"fixture:tool"})"},
        {"data/fixture/data/guns/tool.json",R"({"ammo":"fixture:round","ammo_amount":30,"bolt":"closed_bolt","rpm":600,"bullet":{"damage":1},"fire_mode":["semi"]})"},
        {"assets/fixture/display/guns/tool.json",R"({"muzzle_flash":{"texture":"fixture:flash/quad","scale":0.8}})"}
    };
    if (png) source->files["assets/fixture/textures/flash/quad.png"]="synthetic image bytes (not a GPU decoder test)";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::move(source));
    pack::GunPackRegistry result; result.load(std::move(sources),[](auto const&){},[](auto const&){});
    return result;
}
}

TEST_CASE("Muzzle schema: nullable texture and scale default one, no implicit texture") {
    CHECK_FALSE(pack::parseGunDisplay(nlohmann::json::object()).muzzleFlash);
    CHECK_FALSE(pack::parseGunDisplay({{"muzzle_flash",nullptr}}).muzzleFlash);
    auto empty=pack::parseGunDisplay({{"muzzle_flash",nlohmann::json::object()}}).muzzleFlash;
    REQUIRE(empty); CHECK(empty->scale==1); CHECK_FALSE(empty->texture);
    auto settings=pack::parseGunDisplay({{"muzzle_flash",{{"texture","fixture:flash/quad"},{"scale",.75}}}}).muzzleFlash;
    REQUIRE(settings); CHECK(settings->scale==.75f); CHECK(settings->texture==pack::ResourceId{"fixture","flash/quad"});
    CHECK(model::muzzle::available(settings,0));
    CHECK_FALSE(model::muzzle::available(settings,-1)); CHECK_FALSE(model::muzzle::available(empty,0));
    settings->scale=std::numeric_limits<float>::infinity(); CHECK_FALSE(model::muzzle::available(settings,0));
    CHECK_THROWS(pack::parseGunDisplay({{"muzzle_flash",{{"scale",nlohmann::json::array({1,2})}}}}));
    CHECK_THROWS(pack::parseGunDisplay({{"muzzle_flash",5}}));
    CHECK_FALSE(model::muzzle::suppressedByAttachment()); // explicitly deferred Stage 7 seam
}

TEST_CASE("Muzzle texture resolves Direct textures/path.png without any fallback") {
    auto packs=assets(true); REQUIRE(packs.gun({"fixture","tool"}));
    auto loaded=pack::loadMuzzleAssets(packs,{"fixture","tool"});
    CHECK(loaded.textureId==pack::ResourceId{"fixture","flash/quad"});
    CHECK(loaded.png=="synthetic image bytes (not a GPU decoder test)");
    CHECK_THROWS(pack::loadMuzzleAssets(assets(false),{"fixture","tool"}));
    CHECK_THROWS(pack::loadMuzzleAssets(packs,{"fixture","missing"}));
}

TEST_CASE("Muzzle Java scale ramp at 0, 12.5, 25 and 50 ms; renders at 50, gone at 51") {
    for (float configured:{1.f,.75f,2.f}) {
        CHECK(model::muzzle::scale(configured,0)==0);
        CHECK(model::muzzle::scale(configured,12.5)==configured*.25f);
        CHECK(model::muzzle::scale(configured,25)==configured*.5f);
        CHECK(model::muzzle::scale(configured,50)==configured*.5f);
    }
    model::muzzle::State flash;
    REQUIRE(flash.trigger({1,1000,27.f},true));
    CHECK(flash.expire(1000)); CHECK(flash.expire(1050)); CHECK_FALSE(flash.expire(1051));
    CHECK_FALSE(flash.shot); CHECK_FALSE(flash.captured);
    REQUIRE(flash.trigger({2,1000,27.f},true));
    CHECK_FALSE(flash.expire(1200)); // late first render does not restart duration
}

TEST_CASE("Muzzle presented shot mailbox: per-round mark, no dry fire/reload/bolt, destructive drain") {
    using Event=model::muzzle::Mailbox::Event;
    model::muzzle::Mailbox mailbox;
    for (auto nonShot:{Event::DryFire,Event::Reload,Event::Bolt}) mailbox.event(nonShot,{1,0,0});
    CHECK_FALSE(mailbox.take());
    model::muzzle::State flash;
    for (uint64_t serial=1;serial<=5;++serial) { // semi, AUTO or burst round presentation
        mailbox.event(Event::Shot,{serial,static_cast<int64_t>(serial)*100,static_cast<float>(serial)*10});
        auto shot=mailbox.take(); REQUIRE(shot); CHECK(shot->serial==serial);
        REQUIRE(flash.trigger(*shot,true)); CHECK(flash.shot->rotation==serial*10);
        CHECK_FALSE(mailbox.take()); // another pass cannot replay an event
    }
    mailbox.event(Event::Shot,{6,600,15}); mailbox.event(Event::Shot,{7,601,25});
    mailbox.event(Event::DryFire,{8,602,35});
    auto latest=mailbox.take(); REQUIRE(latest); CHECK(latest->serial==7); // Java latest wins, bounded one
    mailbox.event(Event::Shot,{9,900,0}); mailbox.clear(); CHECK_FALSE(mailbox.take());
    CHECK_FALSE(flash.trigger({10,1000,0},false)); CHECK_FALSE(flash.shot); // no missing-asset spawn
}

TEST_CASE("Muzzle captures full posed locator on first render, then holds it fixed until next shot") {
    auto geometry=model::parseGeoModel(pack::parseJsonText(R"({"format_version":"1.12.0","minecraft:geometry":[{
        "description":{"texture_width":16,"texture_height":16},"bones":[
        {"name":"root","pivot":[0,0,0],"rotation":[0,20,0]},
        {"name":"mounting","parent":"root","pivot":[1,2,3]},
        {"name":"muzzle_flash","parent":"mounting","pivot":[0,4,-8]}]}]})"));
    animation::Pose pose; pose["root"].rotation=glm::vec3(.2,.5,0); pose["mounting"].translation=glm::vec3(.1,.2,.3);
    auto rigid=model::compileRigidGunModel(geometry); model::BoneFrame frame;
    model::evaluateBoneFrame(geometry,rigid,pose,[](auto const& b,auto const* p){return model::gunVisibility(b,p,{});},frame);
    int bone=geometry.find("muzzle_flash"); REQUIRE(bone>=0);
    CHECK_FALSE(frame.visible[bone]); CHECK(frame.parentVisible[bone]);
    auto view=glm::translate(glm::mat4(1),{0,1,-2});
    auto expected=view;
    for (int node:geometry.path(bone)) {
        auto found=pose.find(geometry.bones[node].name);
        expected*=model::partTransform(geometry.bones[node],found==pose.end() ? nullptr : &found->second);
    }
    model::muzzle::State flash; REQUIRE(flash.trigger({1,0,20},true)); CHECK_FALSE(flash.captured);
    CHECK(flash.capture(view*frame.world[bone])); REQUIRE(flash.captured); near(*flash.captured,expected);
    CHECK_FALSE(flash.capture(glm::mat4(3))); near(*flash.captured,expected);
    REQUIRE(flash.trigger({2,40,30},true)); CHECK_FALSE(flash.captured); // new shot recaptures, not every frame
    CHECK(flash.capture(glm::mat4(2))); near(*flash.captured,glm::mat4(2));
}

TEST_CASE("Muzzle SlotModel quad and both layer transforms preserve Java size, spin and translation") {
    auto vertices=model::muzzle::slotVertices(); REQUIRE(vertices.size()==4);
    CHECK(vertices[0].pos==glm::vec3(-.5,.5,-.03125)); CHECK(vertices[2].pos==glm::vec3(.5,1.5,-.03125));
    CHECK(vertices[0].uv==glm::vec2(1,0)); CHECK(vertices[2].uv==glm::vec2(0,1));
    for (bool glow:{false,true}) {
        auto expected=glm::scale(glm::mat4(1),glm::vec3(glow ? .1875f : .375f));
        expected=glm::rotate(expected,glm::radians(72.f),{0,0,1});
        expected=glm::translate(expected,{0,glow ? -.9f : -1.f,0});
        near(model::muzzle::layerTransform(.75f,25,72,glow),expected);
    }
}

TEST_CASE("Muzzle lifecycle invalidates active mark, capture and offset on every scope transition") {
    model::muzzle::Scope scope{1,1,1,0}; model::muzzle::State flash;
    flash.begin(scope); flash.trigger({1,0,0},true); flash.capture(glm::mat4(1));
    flash.begin(scope); CHECK(flash.shot); CHECK(flash.captured);
    for (int change=0;change<4;++change) {
        if (change==0) ++scope.selection; // includes same-ID other slot
        if (change==1) ++scope.dimension;
        if (change==2) ++scope.world;
        if (change==3) ++scope.resources;
        flash.begin(scope); CHECK_FALSE(flash.shot); CHECK_FALSE(flash.captured);
        flash.trigger({1,0,0},true); flash.capture(glm::mat4(1));
    }
    flash.clear(); CHECK_FALSE(flash.shot); CHECK_FALSE(flash.captured);
}

TEST_CASE("Muzzle read-only view offset uses live locator, unchanged x/y and Java tangent z ratio") {
    auto locator=glm::translate(glm::mat4(1),{.2f,-.3f,-2.f});
    auto offset=model::muzzle::viewOffset(locator,45,80); REQUIRE(offset);
    CHECK(offset->x==.2f); CHECK(offset->y==-.3f);
    CHECK(offset->z==doctest::Approx(-2*std::tan(glm::radians(22.5))/std::tan(glm::radians(40.))));
    auto same=model::muzzle::viewOffset(locator,70,70); REQUIRE(same); CHECK(same->z==doctest::Approx(-2));
    CHECK_FALSE(model::muzzle::viewOffset(locator,0,70)); CHECK_FALSE(model::muzzle::viewOffset(locator,70,180));
    model::muzzle::OffsetCache cache; model::muzzle::Scope scope{1,1,1,0}; pack::ResourceId gun{"fixture","tool"};
    cache.publish(scope,3,gun,locator,45,80);
    auto snapshot=cache.get(scope,3,gun); REQUIRE(snapshot); CHECK(snapshot->view==*offset);
    snapshot->view.x=100; CHECK(cache.get(scope,3,gun)->view.x==.2f); // copy, not mutable global
    auto next=glm::translate(locator,{1,0,0}); cache.publish(scope,4,gun,next,45,80);
    CHECK_FALSE(cache.get(scope,3,gun)); CHECK(cache.get(scope,4,gun)->view.x==doctest::Approx(1.2));
    CHECK_FALSE(cache.get(scope,4,{"fixture","other"}));
    for (int change=0;change<4;++change) {
        auto changed=scope;
        if (change==0) ++changed.selection; if (change==1) ++changed.dimension;
        if (change==2) ++changed.world; if (change==3) ++changed.resources;
        CHECK_FALSE(cache.get(changed,4,gun));
    }
    cache.clear(); CHECK_FALSE(cache.get(scope,4,gun));
}
