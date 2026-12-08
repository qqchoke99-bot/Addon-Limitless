#include <doctest/doctest.h>
#include "gun/NativeCrawl.h"
#include "gun/ShooterInaccuracy.h"
#include "model/CameraRecoil.h"
#include "pack/GunPackParser.h"
#include "pack/GunPackLoader.h"

using namespace tacz;

TEST_CASE("Native crawl truth table: swimming wins independently of sneak and ground") {
    for (bool crawl : {false,true}) for (bool swim : {false,true})
    for (bool sneak : {false,true}) for (bool ground : {false,true}) {
        auto pose = gun::nativeCrawl(crawl,swim);
        CHECK(pose == (crawl && !swim));
        CHECK(gun::javaEyeHeight(sneak,swim,false,crawl) ==
            (crawl || swim ? .4 : sneak ? 1.27 : 1.62));
        // Neither being airborne nor sneaking invents/exits native crawl.
        CHECK(gun::inaccuracyType(false,sneak,.2,pose) ==
            (pose ? pack::InaccuracyType::Lie : sneak ? pack::InaccuracyType::Sneak : pack::InaccuracyType::Move));
        CHECK(gun::inaccuracyType(true,sneak,.2,pose) == pack::InaccuracyType::Aim);
        (void)ground; // default Java airborne hip-fire policy remains disabled
    }
}

TEST_CASE("Native crawl spread: Lie defaults and preparation snapshot survive later pose and heat") {
    auto data=pack::parseGunData(nlohmann::json::object());
    gun::AuthInputRing input;
    input.receive({{0,0,0}}); input.receive({{.2,0,0}});
    auto prepared=gun::authInputInaccuracy(input,data,pack::FireMode::Semi,false,true,0,true);
    auto cycle=[prepared] { return prepared; };
    CHECK(prepared.type==pack::InaccuracyType::Lie);
    CHECK(prepared.value==2.5f); // absent map
    data.inaccuracy=std::map<pack::InaccuracyType,float>{{pack::InaccuracyType::Stand,5}};
    CHECK(gun::inaccuracy(data,{},pack::InaccuracyType::Lie)==2.5f); // absent key
    (*data.inaccuracy)[pack::InaccuracyType::Lie]=1.25f;
    pack::GunIndexData index; index.type="rifle"; index.data=pack::ResourceId{"test","gun"};
    auto legacy=pack::parseGunData({{"ammo","test:ammo"},{"fire_mode",{"semi"}},
        {"inaccuracy",{{"stand",5}}}});
    REQUIRE(pack::validateGun(index,legacy).empty());
    CHECK(legacy.inaccuracy->at(pack::InaccuracyType::Lie)==2.5f);
    data.heat=pack::GunHeatData{}; data.heat->max=10;
    data.heat->minInaccuracy=1; data.heat->maxInaccuracy=3;
    CHECK(gun::authInputInaccuracy(input,data,{},false,true,5,true).value==2.5f);
    input.clear();
    CHECK(cycle().type==pack::InaccuracyType::Lie);
    CHECK(cycle().movement.x==.2);
    CHECK(cycle().value==2.5f);
    CHECK(gun::authInputInaccuracy(input,data,{},false,false).type==pack::InaccuracyType::Stand);
    CHECK(gun::inaccuracyType(false,false,.05,false)==pack::InaccuracyType::Stand);
}

TEST_CASE("Native crawl recoil: old pack default half and Taurus multiplier only affect new curves") {
    auto old=pack::parseGunData(nlohmann::json::object());
    auto taurus=pack::parseGunData({{"crawl_recoil_multiplier",.75}});
    CHECK(old.crawlRecoilMultiplier==.5f);
    CHECK(gun::crawlRecoilMultiplier(true)==.5f);
    CHECK(gun::crawlRecoilMultiplier(true,taurus.crawlRecoilMultiplier)==.75f);
    CHECK(gun::crawlRecoilMultiplier(false,taurus.crawlRecoilMultiplier)==1.f);
    for (float aim : {0.f,.5f,1.f}) for (auto data : {old,taurus}) {
        float base=model::cameraRecoilModifier(aim,2);
        CHECK(model::cameraRecoilModifier(aim,2,gun::crawlRecoilMultiplier(true,data.crawlRecoilMultiplier))
            ==doctest::Approx(base*data.crawlRecoilMultiplier));
    }
    std::vector<pack::RecoilKeyFrame> keys{{0,{2,2}},{.1f,{2,2}}};
    bool crawl=true;
    auto captured=gun::crawlRecoilMultiplier(crawl,old.crawlRecoilMultiplier);
    std::mt19937 rng{1};
    auto curve=model::buildRecoilCurve(keys,captured,rng);
    REQUIRE(curve.spline);
    auto tail=curve.spline->evaluate(100).value(); // natural cubic may overshoot
    crawl=false; old.crawlRecoilMultiplier=.1f;
    CHECK(curve.spline->evaluate(30).value()==doctest::Approx(1));
    CHECK(curve.spline->evaluate(100).value()==tail);
    CHECK(gun::crawlRecoilMultiplier(crawl,old.crawlRecoilMultiplier)==1.f);
}
