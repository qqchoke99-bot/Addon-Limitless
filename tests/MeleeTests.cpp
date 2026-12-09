#include <doctest/doctest.h>
#include <limits>
#include <random>
#include "gun/Melee.h"
#include "pack/AttachmentEffects.h"
#include "pack/GunPackParser.h"

using namespace tacz;
namespace m = gun::melee;
namespace {
pack::GunData parse(char const* text) { return pack::parseGunData(pack::parseJsonText(text)); }
m::Action action() { return *m::resolve(parse(R"({"melee":{"default":{}}})").melee); }
m::Box box(glm::dvec3 eye, double size = .3) { return {eye - size, eye + size}; }
// Independent scalar transcription of ModernKineticGunItem:504-542.
bool javaHit(m::Action a, glm::dvec3 eye, float pitch, float yaw, glm::dvec3 target) {
    float rx = static_cast<float>(-pitch * std::numbers::pi / 180);
    float ry = static_cast<float>(-yaw * std::numbers::pi / 180);
    double x = std::cos(rx)*std::sin(ry), y = std::sin(rx), z = std::cos(rx)*std::cos(ry);
    double n = std::sqrt(x*x+y*y+z*z);
    x=x/n*a.distance; y=y/n*a.distance; z=z/n*a.distance;
    double tx=target.x-eye.x+x, ty=target.y-eye.y+y, tz=target.z-eye.z+z;
    double r=std::sqrt(tx*tx+ty*ty+tz*tz);
    return r>=a.distance && std::acos((tx*x+ty*y+tz*z)/(r*a.distance))*180/std::numbers::pi<a.values.rangeAngle/2.f;
}
}

TEST_CASE("Melee POJO missing primitive null and reference null defaults") {
    auto data=parse("{}"); REQUIRE(data.melee); CHECK(data.melee->distance==1); CHECK(data.melee->cooldown==1); CHECK_FALSE(data.melee->defaultMelee);
    CHECK_FALSE(parse(R"({"melee":null})").melee);
    auto defaults=parse(R"({"melee":{"distance":null,"cooldown":null,"default":{}}})");
    REQUIRE(defaults.melee->defaultMelee); auto const& s=*defaults.melee->defaultMelee;
    CHECK(s.distance==1); CHECK(s.rangeAngle==30); CHECK(s.cooldown==0); CHECK(s.damage==0);
    CHECK(s.knockback==.2f); CHECK(s.prep==.1f); CHECK(s.animationType=="melee_push");
    CHECK_FALSE(parse(R"({"melee":{"default":null}})").melee->defaultMelee);
    CHECK_FALSE(parse(R"({"melee":{"default":{"animation_type":null}}})").melee->defaultMelee->animationType);
    CHECK(parse(R"({"melee":{"default":{"animation_type":42}}})").melee->defaultMelee->animationType=="42");
    CHECK(parse(R"({"melee":{"default":{"distance":"2","damage":null,"prepare":9,"effects":false},"stock":false,"bayonet":false}})").melee->defaultMelee->prep==.1f);
}
TEST_CASE("Melee POJO rejects wrong object primitive and numeric types") {
    for(auto text:{R"({"melee":[]})",R"({"melee":true})",R"({"melee":{"default":1}})",R"({"melee":{"distance":false}})",R"({"melee":{"default":{"damage":{}}}})",R"({"melee":{"default":{"animation_type":[]}}})"})
        CHECK_THROWS_AS(parse(text),pack::ParseError);
    for(auto key:{"distance","range_angle","cooldown","damage","knockback","prep"}) {
        nlohmann::json j={{"melee",{{"default",{{key,nullptr}}}}}};
        CHECK_NOTHROW(pack::parseGunData(j));
        j["melee"]["default"][key]=false; CHECK_THROWS_AS(pack::parseGunData(j),pack::ParseError);
    }
}
TEST_CASE("Melee attachment schema retains nullable effects and integer fields") {
    auto a=pack::parseAttachmentMeleeData(nlohmann::json::object()); CHECK(a.knockback==0); REQUIRE(a.effects); CHECK(a.effects->empty());
    a=pack::parseAttachmentMeleeData(pack::parseJsonText(R"({"effects":[null,{"id":"minecraft:slowness","time":2,"amplifier":1,"hide_particles":"true"}]})"));
    REQUIRE(a.effects->size()==2); CHECK_FALSE((*a.effects)[0]); auto e=*(*a.effects)[1];
    CHECK(e.id->toString()=="minecraft:slowness"); CHECK(e.time==2); CHECK(e.amplifier==1); CHECK(e.hideParticles);
    CHECK_FALSE(pack::parseAttachmentMeleeData(pack::parseJsonText(R"({"effects":null})")).effects);
    for(auto text:{R"({"effects":{}})",R"({"effects":[true]})",R"({"effects":[{"time":"1.5"}]})"}) CHECK_THROWS_AS(pack::parseAttachmentMeleeData(pack::parseJsonText(text)),pack::ParseError);
}
TEST_CASE("Melee source selection replaces damage prep angle effects and adds only distance cooldown") {
    auto base=parse(R"({"melee":{"distance":2,"cooldown":0.6,"default":{"distance":1,"damage":3}}})").melee;
    pack::AttachmentMeleeData muzzle,stock; muzzle.distance=5; muzzle.damage=0; muzzle.cooldown=.2f; muzzle.prep=.3f;
    stock.damage=17;
    auto a=m::resolve(base,&muzzle,&stock); REQUIRE(a); CHECK(a->source==m::Source::Muzzle); CHECK(a->distance==7); CHECK(a->cooldown==.8f); CHECK(a->values.damage==0); CHECK(a->values.prep==.3f);
    CHECK(m::resolve(base,nullptr,&stock)->values.damage==17); CHECK(m::resolve(base)->values.damage==3);
    base->defaultMelee.reset(); CHECK_FALSE(m::resolve(base)); CHECK(m::resolve(base,nullptr,&stock));
    muzzle.damage=std::numeric_limits<float>::infinity(); CHECK_FALSE(m::resolve(base,&muzzle,&stock));
}
TEST_CASE("Melee cooldown follows Java float millis and five ms boundary") {
    auto a=action();
    CHECK(m::cooldownRemaining(a,1000,1994)==1); CHECK(m::cooldownRemaining(a,1000,1995)==0); CHECK(m::cooldownRemaining(a,1000,1996)==0);
    for(float seconds:{0.f,.005f,.017f,.5f,.7f,1.2f,60.f}) {
        a.cooldown=seconds;
        for(int elapsed=0;elapsed<61000;elapsed+=7) CHECK(m::cooldownRemaining(a,0,elapsed)==std::max<int64_t>(0,static_cast<int64_t>(seconds*1000.f)-elapsed-5));
    }
    CHECK(m::cooldownRemaining(a,INT64_MIN,INT64_MAX)==0);
}
TEST_CASE("Melee prep zero one multiple ticks fires once and cannot be overwritten after cooldown") {
    for(float seconds:{0.f,.049f,.05f,.1f,.17f,2.f,10.f}) {
        auto a=action(); a.values.prep=seconds; a.cooldown=0;
        m::Preparation p; REQUIRE(p.begin(a)); CHECK_FALSE(p.begin(a));
        for(int i=0;i<static_cast<int>(seconds*20.f);++i) CHECK_FALSE(p.tick());
        CHECK(p.tick()); CHECK_FALSE(p.tick()); REQUIRE(p.begin(a)); p.cancel(); CHECK_FALSE(p.tick());
    }
}
TEST_CASE("Melee rejects nonfinite negative extreme values without enlarging actions") {
    for(float value:{-1.f,1e30f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}) {
        for(auto member:{&pack::MeleeSourceData::distance,&pack::MeleeSourceData::rangeAngle,&pack::MeleeSourceData::cooldown,&pack::MeleeSourceData::damage,&pack::MeleeSourceData::knockback,&pack::MeleeSourceData::prep}) {
            auto a=action(); a.values.*member=value; CHECK_FALSE(m::validSource(a.values));
        }
    }
    for(auto text:{R"({"melee":{"default":{"damage":"NaN"}}})",R"({"melee":{"distance":"Infinity"}})",R"({"melee":{"distance":16,"default":{}}})",R"({"melee":{"distance":0,"default":{"distance":0}}})"}) CHECK_THROWS_AS(parse(text),pack::ParseError);
}
TEST_CASE("Melee geometry forward behind sides pitch scan box large targets LOS and strict angle") {
    auto a=action(); glm::dvec3 eye{0}; auto attacker=box(eye); int calls=0; auto los=[&]{++calls;return true;};
    CHECK(m::hit(a,attacker,eye,0,0,box({0,0,1}),{0,0,1},los));
    for(glm::dvec3 t: {glm::dvec3{0,0,-1},{1,0,0},{-1,0,0},{0,1,0},{0,-1,0}}) CHECK_FALSE(m::hit(a,attacker,eye,0,0,box(t),t,los));
    CHECK(m::hit(a,attacker,eye,-90,0,box({0,1,0}),{0,1,0},los));
    CHECK(m::hit(a,attacker,eye,90,0,box({0,-1,0}),{0,-1,0},los));
    CHECK(m::hit(a,attacker,eye,0,90,box({-1,0,0}),{-1,0,0},los));
    CHECK(m::hit(a,attacker,eye,0,0,box({0,0,2.5}),{0,0,2.5},los)); // eye > L, overlapping scan box
    CHECK_FALSE(m::hit(a,attacker,eye,0,0,box({0,0,4}),{0,0,4},los));
    CHECK(m::hit(a,attacker,eye,0,0,{{-1,-1,1},{1,3,8}},{0,0,7},los)); // large entity
    CHECK_FALSE(m::hit(a,attacker,eye,0,0,box({0,0,1}),{0,0,1},[]{return false;}));
    a.values.rangeAngle=180;
    CHECK_FALSE(m::hit(a,attacker,eye,0,0,box({1,0,-2}),{1,0,-2},los)); // exactly 90 degrees
    CHECK(calls>0);
}
TEST_CASE("Melee geometry pointwise scalar Java oracle with full pitch yaw") {
    std::mt19937 rng{451}; std::uniform_real_distribution<double> pos(-2,2); std::uniform_real_distribution<float> angle(-180,180);
    auto a=action(); auto scan=m::Box{{-10,-10,-10},{10,10,10}};
    for(int i=0;i<20000;++i) {
        glm::dvec3 target{pos(rng),pos(rng),pos(rng)}; float pitch=angle(rng),yaw=angle(rng);
        CHECK(m::hit(a,scan,{0,0,0},pitch,yaw,box(target),target,[]{return true;})==javaHit(a,{0,0,0},pitch,yaw,target));
    }
}
TEST_CASE("Melee M5 resolves muzzle and stock attachments, effects, and client presentation") {
    class MeleePack final : public pack::PackSource {
    public:
        std::string label="melee-m5";
        std::map<std::string,std::string> files{
            {"gunpack.meta.json",R"({"namespace":"m5","name":"M5","version":"1"})"},
            {"data/m5/index/attachments/bayonet.json",R"({"type":"muzzle","data":"m5:bayonet"})"},
            {"data/m5/data/attachments/bayonet.json",R"({"melee":{"distance":2.5,"range_angle":45,"cooldown":0.4,"damage":8,"knockback":0.5,"prep":0.15,"effects":[null,{"id":"minecraft:slowness","time":3,"amplifier":1,"hide_particles":true},{"time":2}]}})"},
            {"data/m5/index/attachments/stock.json",R"({"type":"stock","data":"m5:stock"})"},
            {"data/m5/data/attachments/stock.json",R"({"melee":{"distance":1.2,"range_angle":60,"cooldown":0.2,"damage":4,"knockback":0.8,"prep":0.2}})"}};
        std::string const& name() const override { return label; }
        std::vector<std::string> list(std::string_view prefix) const override {
            std::vector<std::string> out;
            for (auto const& [path,text]:files) if (path.starts_with(prefix)) out.push_back(path);
            return out;
        }
        std::optional<std::string> read(std::string_view path) const override {
            auto it=files.find(std::string(path)); return it==files.end() ? std::nullopt : std::optional(it->second);
        }
    };
    pack::GunPackRegistry packs; std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(std::make_unique<MeleePack>()); packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    auto gun=parse(R"({"melee":{"distance":1,"cooldown":0.5,"default":{"distance":0.5,"damage":2,"animation_type":"melee_push"}}})");
    gun::InstalledAttachments installed{};
    auto def=pack::resolveGunMelee(packs,gun,installed); REQUIRE(def);
    CHECK(def->source==m::Source::Default); CHECK(def->values.damage==2); CHECK(def->effects.empty());
    auto defView=m::presentation(def->source,gun.melee->defaultMelee);
    CHECK(std::string_view(defView.soundKey)=="melee_push"); CHECK_FALSE(defView.stock);
    installed[2]="m5:stock";
    auto stk=pack::resolveGunMelee(packs,gun,installed); REQUIRE(stk);
    CHECK(stk->source==m::Source::Stock); CHECK(stk->distance==doctest::Approx(2.2f)); CHECK(stk->values.damage==4);
    auto stkView=m::presentation(stk->source,gun.melee->defaultMelee);
    CHECK(std::string_view(stkView.soundKey)=="melee_stock"); CHECK(stkView.stock);
    installed[1]="m5:bayonet";
    auto bay=pack::resolveGunMelee(packs,gun,installed); REQUIRE(bay);
    CHECK(bay->source==m::Source::Muzzle); CHECK(bay->distance==doctest::Approx(3.5f));
    CHECK(bay->cooldown==doctest::Approx(0.9f)); CHECK(bay->values.damage==8);
    REQUIRE(bay->effects.size()==1);
    CHECK(bay->effects[0].id->toString()=="minecraft:slowness"); CHECK(bay->effects[0].time==3);
    CHECK(bay->effects[0].amplifier==1); CHECK(bay->effects[0].hideParticles);
    auto bayView=m::presentation(bay->source,gun.melee->defaultMelee);
    CHECK(std::string_view(bayView.soundKey)=="melee_bayonet"); CHECK_FALSE(bayView.stock);
    // Wrong slot never resolves muzzle bayonet as stock.
    installed={}; installed[2]="m5:bayonet";
    CHECK(pack::resolveGunMelee(packs,gun,installed)->source==m::Source::Default);
}
