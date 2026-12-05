#include <doctest/doctest.h>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include "model/ShellEjection.h"
#include "model/RigidGunModel.h"
#include "model/FunctionalBones.h"
#include "model/Aiming.h"
#include "pack/ShellAssets.h"
#include "pack/GunPackParser.h"
#include "lua/AnimationStateMachine.h"

using namespace tacz;
namespace {
void near(glm::mat4 const& a,glm::mat4 const& b) {
    for (int c=0;c<4;++c) for (int r=0;r<4;++r) CHECK(a[c][r]==doctest::Approx(b[c][r]).epsilon(1e-5));
}
class Source final: public pack::PackSource {
public:
    std::map<std::string,std::string> files;
    std::string label="synthetic shell assets";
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
nlohmann::json geometry() {
    return pack::parseJsonText(R"({"format_version":"1.12.0","minecraft:geometry":[{
        "description":{"texture_width":8,"texture_height":8},"bones":[
        {"name":"root","pivot":[0,0,0],"rotation":[0,20,0]},
        {"name":"shell","parent":"root","pivot":[1,2,3]},
        {"name":"shell_1","parent":"root","pivot":[-1,2,3]},
        {"name":"shell_3","parent":"root","pivot":[-2,2,3]},
        {"name":"body","parent":"root","pivot":[0,0,0],"cubes":[
        {"origin":[0,0,0],"size":[1,2,1],"uv":[0,0]}]}]}]})");
}
pack::GunPackRegistry assets(bool model=true,bool texture=true) {
    auto source=std::make_unique<Source>();
    source->files={
        {"data/fixture/index/guns/tool.json",R"({"name":"tool","type":"rifle","display":"fixture:tool","data":"fixture:tool"})"},
        {"data/fixture/data/guns/tool.json",R"({"ammo":"fixture:round","ammo_amount":30,"bolt":"closed_bolt","rpm":600,"bullet":{"damage":1},"reload":{"type":"magazine"},"fire_mode":["semi"]})"},
        {"data/fixture/index/ammo/round.json",R"({"display":"fixture:round","stack_size":30})"},
        {"assets/fixture/display/guns/tool.json",R"({"model":"fixture:tool","texture":"fixture:tool","shell":{}})"},
        {"assets/fixture/display/ammo/round.json",R"({"shell":{"model":"fixture:case","texture":"fixture:case"}})"}
    };
    if (model) source->files["assets/fixture/geo_models/case.json"]=geometry().dump();
    if (texture) source->files["assets/fixture/textures/case.png"]="synthetic PNG bytes (GPU decoder tested live)";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::move(source));
    pack::GunPackRegistry result;
    result.load(std::move(sources),[](auto const&){},[](auto const&){});
    return result;
}
}

TEST_CASE("Shell settings parse Java defaults, explicit values, null and malformed fields") {
    CHECK_FALSE(pack::parseGunDisplay(nlohmann::json::object()).shell);
    CHECK_FALSE(pack::parseGunDisplay({{"shell",nullptr}}).shell);
    auto defaults=pack::parseGunDisplay({{"shell",nlohmann::json::object()}}).shell;
    REQUIRE(defaults);
    CHECK(defaults->initialVelocity==std::array<float,3>{8,5,-.5f});
    CHECK(defaults->randomVelocity==std::array<float,3>{2.5f,1.5f,.25f});
    CHECK(defaults->acceleration==std::array<float,3>{0,-20,0});
    CHECK(defaults->angularVelocity==std::array<float,3>{-720,-720,90});
    CHECK(model::shell::lifetime(*defaults)==1000);
    auto custom=pack::parseGunDisplay(pack::parseJsonText(R"({"shell":{
        "initial_velocity":[5,2,1],"random_velocity":[1,1,0.25],
        "acceleration":[0,-10,0],"angular_velocity":[360,-1200,90],"living_time":1}})")).shell;
    REQUIRE(custom);
    CHECK(custom->initialVelocity==std::array<float,3>{5,2,1});
    CHECK(custom->acceleration==std::array<float,3>{0,-10,0});
    CHECK(model::shell::valid(*custom));
    CHECK_THROWS(pack::parseGunDisplay({{"shell",{{"initial_velocity",{1,2}}}}}));
    CHECK_THROWS(pack::parseGunDisplay({{"shell",{{"initial_velocity",{"1",2,3}}}}}));
    auto bad=*defaults; bad.livingTime=std::numeric_limits<float>::infinity();
    CHECK_FALSE(model::shell::valid(bad));
    CHECK_FALSE(pack::parseAmmoShell(nlohmann::json::object()));
    auto incomplete=pack::parseAmmoShell({{"shell",{{"model","fixture:case"}}}});
    REQUIRE(incomplete); CHECK_FALSE(incomplete->texture);
}

TEST_CASE("Shell assets resolve typed ammo display with no missing-model or texture substitution") {
    auto packs=assets();
    REQUIRE(packs.gun({"fixture","tool"}));
    auto loaded=pack::loadShellAssets(packs,{"fixture","tool"});
    CHECK(loaded.modelId==pack::ResourceId{"fixture","case"});
    CHECK_FALSE(model::bake(loaded.model,[](auto const&,auto const*) { return model::Visit::Draw; }).empty());
    CHECK_THROWS(pack::loadShellAssets(assets(false,true),{"fixture","tool"}));
    CHECK_THROWS(pack::loadShellAssets(assets(true,false),{"fixture","tool"}));
    CHECK_THROWS(pack::loadShellAssets(packs,{"fixture","missing"}));
    auto generation=packs.generation(); packs.clear();
    CHECK(packs.generation()>generation); CHECK_FALSE(packs.ammoShell({"fixture","round"}));
}

TEST_CASE("Shell motion matches Java double math with float velocity addition and handed spin") {
    pack::ShellEjection settings;
    settings.initialVelocity={5,2,1}; settings.randomVelocity={1,1,.25f};
    settings.acceleration={0,-10,0}; settings.angularVelocity={360,-1200,90};
    auto random=model::shell::randomOffset(settings,{.25,.5,.75});
    CHECK(random==glm::vec3(.25f,.5f,.1875f));
    model::shell::Request request{0,1000,random};
    for (int64_t now:{1000,1500,2000}) {
        double t=(now-1000)/1000.;
        glm::dvec3 expected{5.25*t,2.5*t-5*t*t,1.1875*t};
        auto actual=model::shell::displacement(settings,request,now);
        for (int i=0;i<3;++i) CHECK(actual[i]==doctest::Approx(expected[i]));
        auto matrix=glm::translate(glm::mat4(1),glm::vec3(-expected.x,-expected.y,expected.z));
        matrix=glm::rotate(matrix,glm::radians(static_cast<float>(t*360)),glm::vec3(-1,0,0));
        matrix=glm::rotate(matrix,glm::radians(static_cast<float>(t*-1200)),glm::vec3(0,-1,0));
        matrix=glm::rotate(matrix,glm::radians(static_cast<float>(t*90)),glm::vec3(0,0,1));
        matrix=glm::translate(matrix,{0,-1.5f,0});
        near(model::shell::motion(settings,request,now),matrix);
    }
    settings.initialVelocity[0]=16777216.f; request.randomOffset.x=1.f;
    CHECK(model::shell::displacement(settings,request,2000).x==16777216.); // float addition rounds first
}

TEST_CASE("Shell legacy geometry uses Java geometry.model box UV semantics without changing gun loader") {
    auto j=pack::parseJsonText(R"({"format_version":"1.10.0","geometry.model":{
        "texturewidth":8,"textureheight":8,"bones":[{"name":"case","pivot":[0,0,0],
        "rotation":[90,0,0],"mirror":true,"cubes":[{"origin":[0,0,0],"size":[1,2,1],
        "uv":[0,0],"rotation":[30,0,0],"pivot":[1,1,1]}]}]}})");
    auto legacy=model::shell::parseModel(j);
    CHECK(legacy.textureWidth==8); CHECK(legacy.bones.size()==1); // legacy cube rotation ignored
    CHECK(legacy.bones[0].rotation.x==doctest::Approx(glm::radians(90.f)));
    CHECK_FALSE(model::bake(legacy,[](auto const&,auto const*){ return model::Visit::Draw; }).empty());
    CHECK_THROWS(model::parseGeoModel(j)); // existing gun geometry scope unchanged
}

TEST_CASE("Shell queue: one per request, first visible capture, strict wall-time expiry and Java cap") {
    model::shell::Queue queue;
    CHECK(queue.entries.empty()); // no shot-event fallback
    CHECK_FALSE(queue.enqueue({0,0,{}},false)); CHECK(queue.entries.empty());
    CHECK_FALSE(queue.enqueue({-1,0,{}},true));
    CHECK(queue.enqueue({0,0,{}},true)); CHECK(queue.entries.at(0).size()==1);
    CHECK_FALSE(queue.entries.at(0).front().captured);
    auto captured=glm::translate(glm::mat4(1),{1,2,3});
    queue.capture(0,captured); queue.capture(0,glm::mat4(2));
    REQUIRE(queue.entries.at(0).front().captured);
    near(*queue.entries.at(0).front().captured,captured); // never recaptured when gun/camera moves
    pack::ShellEjection settings;
    queue.expire(settings,1000); CHECK(queue.entries.at(0).size()==1); // Java uses >, not >=
    queue.expire(settings,1001); CHECK(queue.entries.empty());
    for (int i=0;i<200;++i) queue.enqueue({0,i,{}},true);
    CHECK(queue.entries.at(0).size()==129); CHECK(queue.entries.at(0).front().request.at==71);
    queue.enqueue({1,200,{}},true); CHECK(queue.entries.at(1).size()==1); // cap is PER WINDOW
    model::shell::Scope scope{1,1,1,0}; queue.begin(scope);
    queue.enqueue({0,1,{}},true); queue.begin(scope); CHECK(queue.entries.at(0).size()==1);
    ++scope.selection; queue.begin(scope); CHECK(queue.entries.empty()); queue.enqueue({0,1,{}},true);
    ++scope.dimension; queue.begin(scope); CHECK(queue.entries.empty()); queue.enqueue({0,1,{}},true);
    ++scope.world; queue.begin(scope); CHECK(queue.entries.empty()); queue.enqueue({0,1,{}},true);
    ++scope.resources; queue.begin(scope); CHECK(queue.entries.empty()); queue.enqueue({0,1,{}},true);
    queue.clear(); CHECK(queue.entries.empty());
    model::shell::Mailbox mailbox;
    CHECK_FALSE(mailbox.push({-1,0,{}},2)); CHECK_FALSE(mailbox.push({2,0,{}},2));
    for (int i=0;i<200;++i) mailbox.push({0,i,{}},2);
    mailbox.push({1,200,{}},2);
    auto requests=mailbox.take(); CHECK(requests.size()==130); CHECK(requests.front().at==71);
    CHECK(mailbox.take().empty()); // multipass draw cannot duplicate an event
    mailbox.push({0,0,{}},1); mailbox.clear(); CHECK(mailbox.take().empty());
}

TEST_CASE("Shell locators use contiguous Java indexing and full posed ancestors, not gun-hidden locator cubes") {
    auto model=model::parseGeoModel(geometry());
    auto windows=model::shell::windows(model);
    REQUIRE(windows.size()==2); CHECK(windows[0]==model.find("shell")); CHECK(windows[1]==model.find("shell_1"));
    auto rigid=model::compileRigidGunModel(model);
    animation::Pose pose; pose["root"].rotation=glm::vec3(0,.5f,0); pose["shell"].translation=glm::vec3(.1,.2,.3);
    model::BoneFrame frame;
    model::evaluateBoneFrame(model,rigid,pose,[](auto const& b,auto const*) { return b.name=="shell" ? model::Visit::Hide : model::Visit::Draw; },frame);
    int bone=windows[0]; CHECK_FALSE(frame.visible[bone]); CHECK(frame.parentVisible[bone]);
    auto root=model::partTransform(model.bones[model.find("root")],&pose["root"]);
    near(frame.world[bone],root*model::partTransform(model.bones[bone],&pose["shell"]));
}

TEST_CASE("Shell projection stays in item/model view frame with current FOV, not cached world camera") {
    auto projection=glm::perspective(glm::radians(70.f),1.7f,.05f,16.f);
    auto correction=model::modelProjectionTransform(projection,45.f);
    auto captured=glm::translate(glm::mat4(1),{.2f,-.1f,-1.f});
    pack::ShellEjection settings; model::shell::Request request{0,0,{}};
    auto shell=model::shell::viewMatrix(correction,captured,settings,request,500);
    near(projection*shell,model::withModelFov(projection,45.f)*captured*model::shell::motion(settings,request,500));
    auto camera=glm::rotate(glm::mat4(1),1.f,{0,1,0});
    near(glm::inverse(camera)*camera*shell,shell); // current basis cancels; no old basis stored
}

TEST_CASE("Shell Lua sink emits exactly scripted requests including delayed cycles, never pellets") {
    auto source=std::make_unique<Source>();
    source->files["assets/fixture/scripts/eject.lua"]=R"(
        local state={}; local M={}
        function M:initialize(c) end
        function M:states() return {state} end
        function state.transition(self,c,input)
            if input=='shoot' then c:popShellFrom(0) end
            if input=='blot' then self.due=c:getCurrentTimestamp()+200 end
        end
        function state.update(self,c)
            if self.due and c:getCurrentTimestamp()>self.due then c:popShellFrom(1); self.due=nil end
        end
        return M
    )";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::move(source));
    pack::GunPackRegistry packs; packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    animation::AnimationFile clips; lua::AnimationContext context;
    std::vector<int> requests; context.emitShell=[&](int window){requests.push_back(window);};
    lua::AnimationStateMachine machine(packs,clips,{"fixture","eject"},context);
    REQUIRE(machine.initialize(0));
    machine.trigger("shoot"); CHECK(requests==std::vector<int>{0}); CHECK(context.shells.empty());
    context.timestamp=1000; machine.trigger("blot"); machine.update(.1); CHECK(requests.size()==1);
    context.timestamp=1200; machine.update(.2); CHECK(requests.size()==1);
    context.timestamp=1201; machine.update(.3); machine.update(.4); CHECK(requests==std::vector<int>{0,1});
}

TEST_CASE("Shell diagnostics are off by default, request-bounded, session-bound and time-limited") {
    model::shell::DiagnosticBudget budget;
    CHECK_FALSE(budget.take(1,0)); budget.arm(1,64,0);
    CHECK_FALSE(budget.take(2,0));
    for (int i=0;i<64;++i) CHECK(budget.take(1,100));
    CHECK_FALSE(budget.take(1,100)); budget.arm(1,1,0); CHECK_FALSE(budget.take(1,20000));
    budget.arm(1,0,0); CHECK_FALSE(budget.take(1,0));
}

TEST_CASE("Third-person shell world capture stays anchored in world space as camera moves") {
    pack::ShellEjection settings;
    settings.initialVelocity={4,2,1}; settings.acceleration={0,-10,0}; settings.angularVelocity={0,0,0};
    glm::vec3 cam0{100.f,64.f,-20.f};
    glm::mat4 bone=glm::translate(glm::mat4(1),{1.5f,-0.25f,2.f})
        *glm::rotate(glm::mat4(1),glm::radians(35.f),{0,1,0})
        *glm::scale(glm::mat4(1),glm::vec3(0.8f));
    auto captured=model::shell::captureWorldPose(bone,cam0);
    CHECK(glm::vec3(captured[3])==glm::vec3(101.5f,63.75f,-18.f));
    model::shell::Request req{0,1000,{}};
    near(model::shell::worldMatrix(captured,cam0,settings,req,1000),bone*model::shell::motion(settings,req,1000));
    glm::vec3 delta{3.f,-1.f,5.f};
    auto moved=model::shell::worldMatrix(captured,cam0+delta,settings,req,1250);
    auto unmoved=model::shell::worldMatrix(captured,cam0,settings,req,1250);
    CHECK(glm::vec3(moved[3]-unmoved[3]).x==doctest::Approx(-delta.x).epsilon(1e-5));
    CHECK(glm::vec3(moved[3]-unmoved[3]).y==doctest::Approx(-delta.y).epsilon(1e-5));
    CHECK(glm::vec3(moved[3]-unmoved[3]).z==doctest::Approx(-delta.z).epsilon(1e-5));
    for (int c=0;c<3;++c) for (int r=0;r<4;++r) CHECK(moved[c][r]==doctest::Approx(unmoved[c][r]).epsilon(1e-5));
}
