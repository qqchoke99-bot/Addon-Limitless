#include <doctest/doctest.h>
#include <cmath>
#include <fstream>
#include <iostream>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include "model/Aiming.h"
#include "model/FunctionalBones.h"
#include "pack/GunPackLoader.h"
#include "pack/GunPackParser.h"
#include "fixtures/AdsJavaValues.h"
using namespace tacz;
namespace {
void matrixEqual(glm::mat4 const& a,glm::mat4 const& b) {
    for (int c=0;c<4;++c) for (int r=0;r<4;++r) CHECK(std::abs(a[c][r]-b[c][r])<=1e-5f);
}
// Frozen 0.4.36 reference, deliberately independent of the new overload.
glm::mat4 oldPlacement(glm::mat4 const& idle,glm::mat4 const& iron,float p) {
    auto alpha=std::clamp(p,0.f,1.f);
    auto rotation=glm::normalize(glm::slerp(glm::normalize(glm::quat_cast(glm::mat3(idle))),
        glm::normalize(glm::quat_cast(glm::mat3(iron))),alpha));
    auto blend=glm::mat4_cast(rotation);
    blend[3]=glm::vec4(glm::mix(glm::vec3(idle[3]),glm::vec3(iron[3]),alpha),1);
    auto m=glm::translate(glm::mat4(1),{0,1.5f,0});
    m=glm::rotate(m,glm::pi<float>(),{0,0,1});
    m=glm::translate(m,{0,1.5f,0});
    return glm::translate(m*blend,{0,-1.5f,0});
}
class AdsSource final:public pack::PackSource {
public:
    std::string label="ads-fixture";
    std::map<std::string,std::string> files{{"gunpack.meta.json",R"({"namespace":"fixture"})"}};
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> out;
        for (auto const& [key,_]:files) if (key.starts_with(prefix)) out.push_back(key);
        return out;
    }
    std::optional<std::string> read(std::string_view path) const override {
        auto i=files.find(std::string(path)); return i==files.end() ? std::nullopt : std::optional(i->second);
    }
};
}
TEST_CASE("ADS presets: all 26 Java easing formulas, aliases and unclamped boundary vectors") {
    std::vector<std::string> names{"linear","smoothstep"};
    for (auto family:{"sine","quad","cubic","quart","quint","expo","circ","back"})
        for (auto direction:{"in","out","in_out"}) names.push_back(std::string("ease_")+direction+"_"+family);
    REQUIRE(names.size()==26);
    constexpr float points[]={-.25f,0,.25f,.5f,.75f,1,1.25f};
    for (size_t i=0;i<names.size();++i) {
        CAPTURE(names[i]);
        auto ease=pack::parseAdsEase(names[i]); REQUIRE(ease); CHECK(static_cast<size_t>(*ease)==i);
        std::string camel; bool upper=false;
        for (char c:names[i]) { if (c=='_') upper=true; else { camel+=upper ? char(c-32) : c; upper=false; } }
        CHECK(pack::parseAdsEase(camel)==ease);
        pack::AdsCurve curve; curve.ease=ease; curve.clamp=false;
        for (size_t j=0;j<7;++j) {
            CAPTURE(points[j]);
            CHECK(std::abs(curve.evaluate(points[j])-javaAdsValues[i][j])<2e-6f);
        }
        curve.clamp=true;
        CHECK(std::abs(curve.evaluate(-1))<1e-6f);
        CHECK(std::abs(curve.evaluate(2)-1)<1e-6f);
    }
    CHECK_FALSE(pack::parseAdsEase("EaseInCubic"));
    pack::AdsCurve back; back.ease=pack::AdsEase::InBack;
    CHECK(back.evaluate(.25f)<0);
    back.ease=pack::AdsEase::OutBack; CHECK(back.evaluate(.75f)>1);
}
TEST_CASE("ADS presets: validation defaults, invalid channels and malformed types") {
    auto empty=pack::parseAdsPreset(pack::parseJsonText(R"({"ads_path":{},"ads_fov":{"model":{}}})"));
    REQUIRE(empty.path); CHECK(empty.path->valid()); CHECK(empty.path->x.clamp);
    REQUIRE(empty.fov); REQUIRE(empty.fov->model); CHECK(pack::adsFovSmooth(empty.fov->model));
    for (auto text:{R"({"start":1,"end":1})",R"({"start":0.8,"end":0.2})",
        R"({"start":-0.1})",R"({"end":1.1})",R"({"ease":"wat"})",R"({"ease":null})"}) {
        auto channel=nlohmann::json::parse(text);
        auto parsed=pack::parseAdsPreset({{"ads_path",{{"x",channel}}},{"ads_fov",{{"model",channel}}}});
        REQUIRE(parsed.path); CHECK_FALSE(parsed.path->valid());
        auto resolved=pack::resolveAdsPreset(pack::legacyAdsPreset(),parsed);
        CHECK_FALSE(resolved.path);
        CHECK(pack::adsFovProgress(resolved.fov->model,.5f)==doctest::Approx(.03125));
        CHECK(pack::adsFovSmooth(resolved.fov->model));
    }
    CHECK_THROWS(pack::parseAdsPreset({{"ads_path",3}}));
    CHECK_THROWS(pack::parseAdsPreset({{"ads_fov",{{"model",{{"start",nlohmann::json::array()}}}}}}));
    auto null=pack::parseAdsPreset({{"ads_path",{{"x",nullptr}}}});
    CHECK_FALSE(null.path->valid());
}
TEST_CASE("ADS presets: Java whole path and FOV override without channel inheritance") {
    auto preset=pack::parseAdsPreset(pack::parseJsonText(R"({"ads_path":{"x":{"ease":"ease_in_cubic"},"y":{"end":0.8}},"ads_fov":{"model":{"start":0.2},"world":{"ease":"smoothstep"}}})"));
    auto overrides=pack::parseAdsPreset(pack::parseJsonText(R"({"ads_path":{"x":{"end":0.5}},"ads_fov":{"model":{"ease":"easeOutCubic","smooth":false}}})"));
    auto result=pack::resolveAdsPreset(preset,overrides);
    REQUIRE(result.path); CHECK(result.path->x.end==.5f); CHECK(result.path->x.ease==pack::AdsEase::Linear);
    CHECK(result.path->y.end==1); // no deep per-axis merge
    REQUIRE(result.fov); REQUIRE(result.fov->model); CHECK(result.fov->model->start==0);
    CHECK_FALSE(pack::adsFovSmooth(result.fov->model));
    CHECK_FALSE(result.fov->world);
    CHECK(pack::adsFovProgress(result.fov->world,.5f)==doctest::Approx(.03125));
    CHECK(pack::adsFovSmooth(result.fov->world));
    CHECK(model::worldAimFov(70,2,.5f,result.fov->world)==doctest::Approx(model::magnificationToFov(70,1.03125f)));
    auto complete=pack::parseAdsPreset(pack::parseJsonText(R"({"ads_fov":{"model":{"ease":"ease_in_quad","smooth":false},"world":{"ease":"ease_out_quad","smooth":false}}})"));
    auto replaced=pack::resolveAdsPreset(preset,complete);
    REQUIRE(replaced.fov); REQUIRE(replaced.fov->model); REQUIRE(replaced.fov->world);
    CHECK(replaced.fov->model->start==0);
    CHECK(pack::adsFovProgress(replaced.fov->model,.5f)==doctest::Approx(.25));
    CHECK(pack::adsFovProgress(replaced.fov->world,.5f)==doctest::Approx(.75));
    CHECK_FALSE(pack::adsFovSmooth(replaced.fov->world));
    auto inherited=pack::resolveAdsPreset(preset,pack::parseAdsPreset(nlohmann::json::object()));
    REQUIRE(inherited.fov); REQUIRE(inherited.fov->model); REQUIRE(inherited.fov->world);
    CHECK(inherited.fov->model->start==.2f);
    CHECK(inherited.fov->world->ease==pack::AdsEase::Smoothstep);
    CHECK(pack::adsFovProgress(inherited.fov->world,.25f)==doctest::Approx(.15625));
    auto invalid=pack::parseAdsPreset(pack::parseJsonText(R"({"ads_fov":{"world":{"ease":"bad"}}})"));
    CHECK(pack::adsFovProgress(pack::resolveAdsPreset(preset,invalid).fov->world,.5f)==doctest::Approx(.03125));
    CHECK(pack::adsFovSmooth(pack::resolveAdsPreset(preset,invalid).fov->world));
}
TEST_CASE("ADS presets: JSONC loading later pack override missing warning once and reload fallback") {
    auto first=std::make_unique<AdsSource>();
    first->files["assets/fixture/ads_presets/nested/test.json"]=R"({"ads_fov":{"model":{"ease":"ease_in_cubic"}}})";
    first->files["assets/fixture/display/guns/a.json"]=R"({"ads_preset":"fixture:nested/test"})";
    first->files["assets/fixture/display/guns/b.json"]=R"({"ads_preset":"fixture:missing"})";
    first->files["assets/fixture/display/guns/c.json"]=R"({"ads_preset":"fixture:missing"})";
    auto second=std::make_unique<AdsSource>();
    second->files["assets/fixture/ads_presets/nested/test.json"]="{// comment\n\"ads_fov\":{\"model\":{\"ease\":\"smoothstep\"}}}";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::move(first)); sources.push_back(std::move(second));
    pack::GunPackRegistry registry; std::vector<std::string> warnings;
    registry.load(std::move(sources),[](auto const&){},[&](auto const& s){warnings.push_back(s);});
    REQUIRE(warnings.size()==1); CHECK(warnings[0].find("fixture:missing")!=std::string::npos);
    auto a=registry.gunDisplay({"fixture","a"}); REQUIRE(a); CHECK(a->ads.fov->model->ease==pack::AdsEase::Smoothstep);
    auto b=registry.gunDisplay({"fixture","b"}); REQUIRE(b); CHECK(b->ads.path->x.clamp==false);
    CHECK(pack::adsFovProgress(b->ads.fov->model,.5f)==doctest::Approx(.03125));
    auto generation=registry.generation();
    auto third=std::make_unique<AdsSource>();
    third->files["assets/tacz/ads_presets/legacy.json"]=R"({"ads_fov":{"model":{"ease":"linear"}}})";
    third->files["assets/fixture/display/guns/a.json"]="{}";
    std::vector<std::unique_ptr<pack::PackSource>> reload; reload.push_back(std::move(third));
    registry.load(std::move(reload),[](auto const&){},[](auto const&){});
    CHECK(registry.generation()>generation);
    CHECK(registry.gunDisplay({"fixture","a"})->ads.fov->model->ease==pack::AdsEase::Linear);
}
TEST_CASE("ADS presets: model_fov and zoom_model_fov defaults and safe perspective validation") {
    auto d=pack::parseGunDisplay(nlohmann::json::object()); CHECK(d.modelFov==70); CHECK(d.zoomModelFov==70);
    for (auto value:{"0","-1","180","999","\"NaN\"","\"Infinity\""}) {
        auto j=pack::parseJsonText(std::string("{\"model_fov\":")+value+",\"zoom_model_fov\":"+value+"}");
        auto invalid=pack::parseGunDisplay(j); CHECK(invalid.modelFov==70); CHECK(invalid.zoomModelFov==70);
    }
    auto pkm=pack::parseGunDisplay({{"model_fov",60},{"zoom_model_fov",45}});
    CHECK(pkm.modelFov==60); CHECK(pkm.zoomModelFov==45);
    CHECK(pack::parseGunDisplay({{"zoom_model_fov",100}}).zoomModelFov==100); // Java 1.2 no 70 upper cap
    auto p=glm::perspective(glm::radians(70.f),16.f/9,.05f,1000.f);
    CHECK(model::withModelFov(p,pkm.modelFov)[1][1]/p[1][1]==doctest::Approx(1.212795));
    matrixEqual(model::withModelFov(p,d.modelFov),p);
}
TEST_CASE("ADS presets: malformed preset is skipped while invalid channels fall back without rejecting display") {
    auto source=std::make_unique<AdsSource>();
    source->files["assets/fixture/ads_presets/bad.json"]=R"({"ads_path":3})";
    source->files["assets/fixture/display/guns/a.json"]=R"({"ads_preset":"fixture:bad","ads_path":{"x":{"start":0.8,"end":0.1}},"ads_fov":{"model":{"ease":"bad"}}})";
    source->files["assets/fixture/display/guns/b.json"]=R"({"ads_preset":"tacz:legacy"})";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::move(source));
    pack::GunPackRegistry registry; std::vector<std::string> warnings;
    registry.load(std::move(sources),[](auto const&){},[&](auto const& text){warnings.push_back(text);});
    CHECK(warnings.size()==2); // failed file + one missing reference, not per-curve warnings (Java policy)
    auto a=registry.gunDisplay({"fixture","a"}); REQUIRE(a); CHECK_FALSE(a->ads.path);
    CHECK(pack::adsFovProgress(a->ads.fov->model,.5f)==doctest::Approx(.03125));
    auto b=registry.gunDisplay({"fixture","b"}); REQUIRE(b);
    CHECK_FALSE(b->ads.path->rotation.clamp); CHECK(pack::adsFovSmooth(b->ads.fov->world));
}
TEST_CASE("ADS presets: legacy placement frozen 0.4.36 reference at all eleven progress points") {
    auto idle=glm::rotate(glm::translate(glm::mat4(1),{.25f,.7f,-1.3f}),.3f,{0,1,0});
    auto iron=glm::rotate(glm::translate(glm::mat4(1),{0,.84f,-1.08f}),-.2f,{1,0,0});
    auto legacy=pack::legacyAdsPreset();
    for (int i=0;i<=10;++i) {
        float p=i/10.f; CAPTURE(p);
        auto before=oldPlacement(idle,iron,p),after=model::firstPersonAimTransform(idle,iron,p,legacy.path);
        matrixEqual(before,after);
        float maxDelta=0;
        for (int c=0;c<4;++c) for (int r=0;r<4;++r) maxDelta=std::max(maxDelta,std::abs(before[c][r]-after[c][r]));
        CHECK(maxDelta==0);
        auto oldFov=std::lerp(70.f,45.f,p);
        auto newFov=model::modelAimFov(70,45,p,legacy.fov->model);
        float javaProgress=p<=0 ? 0 : p>=1 ? 1 : static_cast<float>(std::pow(2,10.0*p-10));
        CHECK(newFov==doctest::Approx(std::lerp(70.f,45.f,javaProgress)));
        if (i==0 || i==10) CHECK(newFov==oldFov); else CHECK(newFov>oldFov);
        std::cout<<"[ads legacy] p="<<p<<" placementMaxDelta="<<maxDelta<<" oldTarget="<<oldFov<<" java120Target="<<newFov<<'\n';
    }
    CHECK(model::modelAimFov(70,45,.5f,legacy.fov->model)==doctest::Approx(69.21875));
}
TEST_CASE("ADS presets: independently curved translation rotation overshoot and FOV dynamics") {
    auto idle=glm::translate(glm::mat4(1),{1,2,3});
    auto iron=glm::translate(glm::mat4(1),{5,6,7});
    pack::AdsPath path;
    path.x.ease=pack::AdsEase::OutCubic; path.y.end=.8f; path.z.start=.2f;
    auto got=model::firstPersonAimTransform(idle,iron,.5f,path);
    auto expected=idle;
    expected[3]=glm::vec4(1+4*.875f,2+4*.625f,3+4*.375f,1);
    matrixEqual(got,model::firstPersonAimTransform(expected,expected,0));
    path.x.ease=pack::AdsEase::OutBack;
    auto overshoot=model::firstPersonAimTransform(idle,iron,.75f,path);
    CHECK(overshoot[3].x < -5); // outer Rz flips positive X overshoot
    auto legacy=pack::legacyAdsPreset();
    auto outside=model::firstPersonAimTransform(idle,iron,1.1f,legacy.path);
    CHECK(outside[3].x < -5); // clamp=false is honored beyond smoothing endpoint
    model::AimDynamics dynamics(.5f,1.2f,.5f); dynamics.reset(60);
    CHECK(dynamics.update(60,.1)==doctest::Approx(60));
    auto target=model::modelAimFov(60,45,.5f,legacy.fov->model);
    CHECK(dynamics.update(target,.006)>target);
    dynamics.reset(60); CHECK(dynamics.update(60,0)==60);
}
TEST_CASE("ADS presets: author FOV independent of native projection aspect and depth correction") {
    auto legacy=pack::legacyAdsPreset();
    for (float native:{30.f,70.f,110.f}) for (float aspect:{1.f,16.f/9,21.f/9})
        for (float author:{60.f,62.5f,70.f}) for (int depth:{0,1,2}) {
            auto p=glm::perspective(glm::radians(native),aspect,.05f,1000.f);
            auto target=model::modelAimFov(author,45,0,legacy.fov->model);
            CHECK(target==author);
            auto corrected=p*model::modelProjectionTransform(p,target,depth);
            CHECK(model::projectionFov(corrected)==doctest::Approx(author));
            CHECK(corrected[1][1]/corrected[0][0]==doctest::Approx(aspect));
            if (depth==0) {
                CHECK(corrected[2][2]==doctest::Approx(p[2][2]));
                CHECK(corrected[3][2]==doctest::Approx(p[3][2]));
            }
        }
    matrixEqual(model::modelProjectionTransform(glm::mat4(1),60,0),glm::mat4(1));
}
TEST_CASE("ADS presets: rotation uses its own eased shortest arc without translation coupling") {
    auto idle=glm::translate(glm::mat4(1),{1,2,3});
    auto iron=glm::rotate(glm::translate(glm::mat4(1),{5,6,7}),glm::radians(90.f),{0,1,0});
    pack::AdsPath path; path.rotation.ease=pack::AdsEase::OutSine;
    path.x.start=path.y.start=path.z.start=.75f;
    auto got=model::firstPersonAimTransform(idle,iron,.5f,path);
    auto expected=glm::rotate(idle,glm::radians(90.f)*std::sqrt(.5f),{0,1,0});
    matrixEqual(got,model::firstPersonAimTransform(expected,expected,0));
    path.rotation.ease=pack::AdsEase::OutBack;
    auto back=model::firstPersonAimTransform(glm::mat4(1),iron,.75f,path);
    CHECK(std::isfinite(glm::determinant(back)));
    CHECK(glm::determinant(back)==doctest::Approx(1));
}
TEST_CASE("ADS presets: legacy Java Expo targets feed the unchanged independent FOV smoother") {
    auto legacy=pack::legacyAdsPreset();
    model::AimDynamics oldLinear(.5f,1.2f,.5f),javaReference(.5f,1.2f,.5f),production(.5f,1.2f,.5f);
    oldLinear.reset(70); javaReference.reset(70); production.reset(70);
    bool differs=false;
    for (int i=0;i<=200;++i) {
        float p=i<=100 ? i/100.f : (200-i)/100.f;
        float expo=p<=0 ? 0 : p>=1 ? 1 : static_cast<float>(std::pow(2,10.0*p-10));
        auto reference=javaReference.update(std::lerp(70.f,45.f,expo),.006);
        auto actual=production.update(model::modelAimFov(70,45,p,legacy.fov->model),.006);
        CHECK(std::abs(reference-actual)<=1e-5f);
        auto before=oldLinear.update(std::lerp(70.f,45.f,p),.006);
        differs|=std::abs(before-actual)>.1f;
    }
    CHECK(differs);
}
TEST_CASE("ADS presets: world FOV consumes raw curve progress preserves Back and no zoom is identity") {
    auto legacy=pack::legacyAdsPreset();
    CHECK(model::worldAimFov(70,2,.5f,legacy.fov->world)==doctest::Approx(model::magnificationToFov(70,1.03125f)));
    pack::AdsCurve curve; curve.ease=pack::AdsEase::InOutCubic;
    CHECK(model::worldAimFov(70,2,.25f,curve)==doctest::Approx(model::magnificationToFov(70,1.0625f)));
    curve.ease=pack::AdsEase::OutBack;
    CHECK(model::worldAimFov(70,2,.75f,curve)<model::worldAimFov(70,2,1,curve));
    for (float p:{0.f,.25f,.5f,.75f,1.f})
        CHECK(model::worldAimFov(70,1,p,curve)==doctest::Approx(70));
    curve.smooth=false; CHECK_FALSE(pack::adsFovSmooth(curve));
    curve.end=0; CHECK(pack::adsFovSmooth(curve));
    CHECK(model::worldAimFov(70,2,.5f,curve)==doctest::Approx(model::worldAimFov(70,2,.5f,std::nullopt)));
}
TEST_CASE("ADS presets: both official packs model FOV and preset distributions by gun index") {
#ifdef TACZ_PROJECT_DIR
    for (auto version:{"1.1.8","1.2.0"}) {
        auto root=std::filesystem::path(TACZ_PROJECT_DIR)/"_reference"/(std::string("TACZ-")+version)
            /"src/main/resources/assets/tacz/custom/tacz_default_gun";
        std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(pack::openFolderPack(root));
        pack::GunPackRegistry registry; registry.load(std::move(sources),[](auto const&){},[](auto const&){});
        std::map<float,int> modelCounts; int renew=0,missingModel=0,missingZoom=0,missingPreset=0;
        for (auto const& [id,gun]:registry.guns()) {
            REQUIRE(gun.index.display); auto d=registry.gunDisplay(*gun.index.display); REQUIRE(d);
            ++modelCounts[d->modelFov]; missingModel+=!d->raw.contains("model_fov");
            missingZoom+=!d->raw.contains("zoom_model_fov"); missingPreset+=!d->adsPreset;
            renew+=d->adsPreset==pack::ResourceId{"tacz","renew"};
            CHECK(model::modelAimFov(d->modelFov,d->zoomModelFov,0,d->ads.fov ? d->ads.fov->model : std::nullopt)==d->modelFov);
        }
        if (std::string_view(version)=="1.1.8") {
            CHECK(registry.guns().size()==54); CHECK(modelCounts[70]==54); CHECK(missingModel==54);
            CHECK(missingZoom==24); CHECK(missingPreset==54); CHECK(renew==0);
        } else {
            CHECK(registry.guns().size()==70); CHECK(modelCounts[60]==67); CHECK(modelCounts[62.5f]==1);
            CHECK(modelCounts[70]==2); CHECK(missingModel==2); CHECK(missingZoom==0); CHECK(renew==67);
            auto pkm=registry.gunDisplay({"tacz","pkm_display"}); REQUIRE(pkm);
            CHECK(pkm->ads.path->z.start==.2f); CHECK(pkm->ads.fov->model->ease==pack::AdsEase::InOutCubic);
        }
    }
#endif
}
