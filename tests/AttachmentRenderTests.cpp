#include <doctest/doctest.h>
#include <filesystem>
#include "gun/InstalledAttachments.h"
#include "model/AttachmentPlacement.h"
#include "model/AttachmentRenderState.h"
#include "model/RigidGunModel.h"
#include "pack/GunPackParser.h"

using namespace tacz;
namespace {
using json=nlohmann::json;
gun::NbtReader view(json const& item) {
    return [&item](auto const& path,std::string const& key,int mode)->json {
        auto node=&item;
        for (auto const& part:path) {
            if (!node->is_object() || !node->contains(part) || !(*node)[part].is_object()) return {};
            node=&(*node)[part];
        }
        if (!node->is_object() || !node->contains(key)) return {};
        auto const& value=(*node)[key];
        if (mode) return value;
        if (value.is_object()) return 10;
        if (value.is_string()) return 8;
        if (value.is_number_integer()) return key=="Count" ? 1 : 3;
        return {};
    };
}
class Source final:public pack::PackSource {
public:
    std::map<std::string,std::string> files;
    std::string label="attachment render fixture";
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> result;
        for (auto const& [path,_]:files) if (path.starts_with(prefix)) result.push_back(path);
        return result;
    }
    std::optional<std::string> read(std::string_view path) const override {
        if (path=="gunpack.meta.json") return R"({"namespace":"fixture"})";
        auto it=files.find(std::string(path));
        return it==files.end() ? std::nullopt : std::optional(it->second);
    }
};
json geo() {
    return pack::parseJsonText(R"({"format_version":"1.12.0","minecraft:geometry":[{
        "description":{"texture_width":16,"texture_height":16},"bones":[
        {"name":"root","pivot":[0,0,0],"rotation":[0,20,0]},
        {"name":"scope_pos","parent":"root","pivot":[1,4,3]},
        {"name":"body","parent":"root","pivot":[0,0,0],"cubes":[
        {"origin":[0,0,0],"size":[1,2,1],"uv":[0,0]}]},
        {"name":"division","parent":"root","pivot":[0,0,-120],"cubes":[
        {"origin":[0,0,-120],"size":[1,1,0],"uv":[0,0]}]}]}]})");
}
pack::GunPackRegistry registry(int level=0,std::string mode="valid") {
    auto source=std::make_unique<Source>();
    for (auto const& type:gun::AttachmentTypes) {
        if (type.constant=="NONE") continue;
        auto name=std::string(type.serialized);
        source->files["data/fixture/index/attachments/"+name+".json"]=json{
            {"type",name},{"data","fixture:"+name},{"display","fixture:"+name}}.dump();
        source->files["data/fixture/data/attachments/"+name+".json"]=json{{"extended_mag_level",level}}.dump();
        json display={{"model","fixture:part"},{"texture","fixture:part"},{"show_muzzle",true},{"show_mount",false}};
        if (mode=="no-model") display.erase("model");
        if (mode=="no-texture") display.erase("texture");
        if (mode=="no-model-and-texture") { display.erase("model"); display.erase("texture"); }
        if (mode!="no-display") source->files["assets/fixture/display/attachments/"+name+".json"]=display.dump();
    }
    if (mode!="missing-model") source->files["assets/fixture/geo_models/part.json"]=mode=="bad-model" ? "{}" : geo().dump();
    if (mode!="missing-texture") source->files["assets/fixture/textures/part.png"]="synthetic PNG (GPU decoding verified separately)";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::move(source));
    pack::GunPackRegistry result; result.load(std::move(sources),[](auto const&){},[](auto const&){});
    return result;
}
model::Visit visibility(std::string const& name,model::GunRenderState const& state) {
    model::Bone bone; bone.name=name; return model::gunVisibility(bone,nullptr,state);
}
}

TEST_CASE("Render attachment reader rejects retained empty stacks and respects all six typed slots") {
    json item=json::object(); gun::AllowedAttachmentTypes allowed;
    for (size_t i=0;i<gun::RenderAttachmentSlots;++i) {
        auto const& type=gun::AttachmentTypes[i]; allowed.emplace_back(type.serialized);
        item["Attachment"+std::string(type.constant)]={{"id","tacz:attachment"},{"Count",1},{"tag",{{"AttachmentId","fixture:"+std::string(type.serialized)}}}};
    }
    auto original=item;
    auto ids=gun::readInstalledAttachments(&allowed,view(item));
    for (size_t i=0;i<ids.size();++i) CHECK(ids[i]=="fixture:"+std::string(gun::AttachmentTypes[i].serialized));
    for (auto count:{0,-1}) {
        item=original; item["AttachmentSCOPE"]["Count"]=count;
        CHECK(gun::readInstalledAttachments(&allowed,view(item))[0].empty());
    }
    for (auto field:{"id","Count","tag"}) {
        item=original; item["AttachmentSCOPE"].erase(field);
        CHECK(gun::readInstalledAttachments(&allowed,view(item))[0].empty());
    }
    item=original; item["AttachmentSCOPE"]={{"id","minecraft:air"},{"Count",0}};
    CHECK(gun::readInstalledAttachments(&allowed,view(item))[0].empty());
    item=original; item["AttachmentSCOPE"]["tag"]["AttachmentId"]="Invalid:ID";
    CHECK(gun::readInstalledAttachments(&allowed,view(item))[0].empty());
    CHECK(gun::readInstalledAttachments(nullptr,view(original))==gun::InstalledAttachments{});
    CHECK(gun::readInstalledAttachments(&allowed,{})==gun::InstalledAttachments{});
}

TEST_CASE("Attachment render resolution uses index display model texture and rejects unavailable assets") {
    auto packs=registry(); gun::InstalledAttachments raw{};
    for (size_t i=0;i<raw.size();++i) raw[i]="fixture:"+std::string(gun::AttachmentTypes[i].serialized);
    auto ids=pack::resolveRenderAttachments(packs,raw);
    for (auto const& id:ids) {
        REQUIRE(id);
        auto loaded=pack::loadAttachmentAssets(packs,*id);
        CHECK(loaded.modelId==pack::ResourceId{"fixture","part"});
        CHECK(loaded.textureId==pack::ResourceId{"fixture","part"});
        CHECK_FALSE(loaded.png.empty());
        CHECK_FALSE(model::bake(loaded.model,model::attachmentVisibility).empty());
    }
    for (auto mode:{"no-display","no-model","no-texture","missing-model","missing-texture","bad-model"}) {
        CAPTURE(mode); CHECK_THROWS(pack::loadAttachmentAssets(registry(0,mode),{"fixture","scope"}));
    }
    CHECK_THROWS(pack::loadAttachmentAssets(packs,{"fixture","unknown"}));
    CHECK_FALSE(pack::loadOptionalAttachmentAssets(registry(0,"no-model-and-texture"),{"fixture","scope"}).has_value());
    for (auto mode:{"no-display","no-model","no-texture","missing-model","missing-texture","bad-model"}) {
        CAPTURE(mode); CHECK_THROWS(pack::loadOptionalAttachmentAssets(registry(0,mode),{"fixture","scope"}));
    }
    raw[0]="fixture:unknown"; raw[1]="fixture:scope"; raw[2]="INVALID";
    auto invalid=pack::resolveRenderAttachments(packs,raw);
    CHECK_FALSE(invalid[0]); CHECK_FALSE(invalid[1]); CHECK_FALSE(invalid[2]);
}

TEST_CASE("Installed slots hide only matching defaults and preserve the MUZZLE show_muzzle exception") {
    constexpr std::array<std::string_view,6> names{"scope","muzzle","stock","grip","laser","extended_mag"};
    for (size_t slot=0;slot<names.size();++slot) {
        model::GunRenderState state;
        for (auto name:names) CHECK(visibility(std::string(name)+"_default",state)==model::Visit::Draw);
        state.attachments[slot]=true;
        for (size_t i=0;i<names.size();++i)
            CHECK(visibility(std::string(names[i])+"_default",state)==(i==slot ? model::Visit::Hide : model::Visit::Draw));
        CHECK(visibility(std::string(names[slot])+"_pos",state)==model::Visit::Hide);
    }
    model::GunRenderState muzzle; muzzle.attachments[1]=true;
    for (bool show:{false,true}) {
        muzzle.showMuzzle=show;
        CHECK(visibility("muzzle_default",muzzle)==(show ? model::Visit::Draw : model::Visit::Hide));
    }
}

TEST_CASE("Scope mount carry sights and grip laser handguards follow Java conditional visibility") {
    model::GunRenderState state;
    for (bool scope:{false,true}) for (bool mount:{false,true}) {
        state.attachments[0]=scope; state.showMount=mount;
        CHECK(visibility("mount",state)==(scope && mount ? model::Visit::Draw : model::Visit::Hide));
        CHECK(visibility("sight_folded",state)==(scope ? model::Visit::Draw : model::Visit::Hide));
        for (auto n:{"carry","sight"}) CHECK(visibility(n,state)==(scope ? model::Visit::Hide : model::Visit::Draw));
    }
    for (bool grip:{false,true}) for (bool laser:{false,true}) {
        state.attachments[3]=grip; state.attachments[4]=laser;
        CHECK(visibility("handguard_default",state)==(grip || laser ? model::Visit::Hide : model::Visit::Draw));
        CHECK(visibility("handguard_tactical",state)==(grip || laser ? model::Visit::Draw : model::Visit::Hide));
    }
}

TEST_CASE("Magazine render level 0 through 3 and out of range select one gun mesh without changing ammo") {
    for (int level:{-2,-1,0,1,2,3,4,99}) {
        auto packs=registry(level); pack::RenderAttachments ids{}; ids[5]=pack::ResourceId{"fixture","extended_mag"};
        model::GunRenderState state; state.ammoCount=17;
        model::applyAttachmentRenderState(state,packs,ids);
        int expected=level>=0 && level<=3 ? level : 0;
        CHECK(state.extendedMagLevel==expected); CHECK(state.ammoCount==17);
        for (int n=0;n<4;++n) CHECK(visibility(n ? "mag_extended_"+std::to_string(n) : "mag_standard",state)
            ==(n==expected ? model::Visit::Draw : model::Visit::Hide));
        model::applyAttachmentRenderState(state,packs,{});
        CHECK(state.extendedMagLevel==0); CHECK_FALSE(state.attachments[5]);
    }
    auto packs=registry(); pack::RenderAttachments ids{};
    ids[0]=pack::ResourceId{"fixture","scope"}; ids[1]=pack::ResourceId{"fixture","muzzle"};
    model::GunRenderState state; model::applyAttachmentRenderState(state,packs,ids);
    CHECK_FALSE(state.showMount); CHECK(state.showMuzzle);
}

TEST_CASE("Attachment animated locator matrix includes hidden locator ancestors and cancels independent root origin") {
    auto gun=model::parseGeoModel(geo()); auto rigid=model::compileRigidGunModel(gun);
    animation::Pose pose; pose["root"].translation=glm::vec3{.2f,.3f,.4f};
    pose["scope_pos"].rotation=glm::vec3{.1f,.2f,.3f};
    model::GunRenderState state; state.attachments[0]=true;
    model::BoneFrame frame;
    model::evaluateBoneFrame(gun,rigid,pose,[&](auto const& b,auto const* p){return model::gunVisibility(b,p,state);},frame);
    int locator=gun.find("scope_pos"); REQUIRE(locator>=0);
    CHECK_FALSE(frame.visible[locator]); CHECK(frame.parentVisible[locator]);
    glm::mat4 java(1);
    for (auto i:gun.path(locator)) {
        auto it=pose.find(gun.bones[i].name);
        java*=model::partTransform(gun.bones[i],it==pose.end() ? nullptr : &it->second);
    }
    java=glm::translate(java,{0,-1.5f,0});
    auto actual=model::attachmentPlacement(frame.world[locator]);
    for (int c=0;c<4;++c) for (int r=0;r<4;++r) CHECK(actual[c][r]==doctest::Approx(java[c][r]).epsilon(1e-5));
    model::Bone root; root.pivot={0,24,0};
    auto origin=actual*model::partTransform(root)*glm::vec4{0,0,0,1};
    for (int axis=0;axis<4;++axis) CHECK(origin[axis]==doctest::Approx(frame.world[locator][3][axis]));
    auto attachment=model::parseGeoModel(geo());
    auto local=model::compileRigidGunModel(attachment); model::BoneFrame rest;
    model::evaluateBoneFrame(attachment,local,{},model::attachmentVisibility,rest);
    auto baked=model::bake(attachment,model::attachmentVisibility);
    auto flattened=model::flattenRigidGunModel(local,rest);
    REQUIRE(baked.size()==flattened.size());
    for (size_t i=0;i<baked.size();++i) for (int axis=0;axis<3;++axis)
        CHECK(baked[i].pos[axis]==doctest::Approx(flattened[i].pos[axis]).epsilon(1e-5));
    CHECK_FALSE(rest.visible[attachment.find("division")]);
    auto visible=[](auto const&,auto const*){return model::Visit::Hide;};
    model::evaluateBoneFrame(gun,rigid,pose,visible,frame); CHECK_FALSE(frame.parentVisible[locator]);
}

TEST_CASE("No installed attachments retain the 0.4.78 gun bone visibility contract") {
    model::GunRenderState empty;
    for (auto name:{"mount","sight_folded","handguard_tactical","muzzle_pos","stock_pos","grip_pos","laser_pos","extended_mag_pos","mag_extended_1","mag_extended_2","mag_extended_3"})
        CHECK(visibility(name,empty)==model::Visit::Hide);
    for (auto name:{"scope_pos","carry","sight","handguard_default","scope_default","muzzle_default","stock_default","grip_default","laser_default","extended_mag_default","mag_standard","body"})
        CHECK(visibility(name,empty)==model::Visit::Draw);
}

TEST_CASE("Reference 1.2.0 ACOG muzzle and grip resolve real model texture assets with equivalent bake rigid geometry") {
    auto root=std::filesystem::path(TACZ_PROJECT_DIR)/"_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
    REQUIRE(std::filesystem::exists(root/"gunpack.meta.json"));
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(root));
    pack::GunPackRegistry packs; packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    for (auto name:{"scope_acog_ta31","muzzle_brake_pioneer","grip_vertical_military"}) {
        CAPTURE(name);
        auto loaded=pack::loadAttachmentAssets(packs,{"tacz",name});
        CHECK(loaded.modelId.path.starts_with("attachment/"));
        REQUIRE(loaded.png.size()>=8);
        CHECK(loaded.png.substr(0,8)==std::string("\x89PNG\r\n\x1a\n",8));
        auto baked=model::bake(loaded.model,model::attachmentVisibility);
        REQUIRE_FALSE(baked.empty());
        auto rigid=model::compileRigidGunModel(loaded.model); model::BoneFrame frame;
        model::evaluateBoneFrame(loaded.model,rigid,{},model::attachmentVisibility,frame);
        auto flattened=model::flattenRigidGunModel(rigid,frame);
        REQUIRE(baked.size()==flattened.size());
        // Precision-domain partition preserves order and values; only GPU upload shifts origin.
        for (size_t i=0;i<baked.size();++i) for (int axis=0;axis<3;++axis)
            CHECK(baked[i].pos[axis]==doctest::Approx(flattened[i].pos[axis]).epsilon(1e-5));
    }
}
TEST_CASE("attachment_adapter children render when matching any installed attachment display adapter") {
    pack::GunPackRegistry packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    packs.load(std::move(sources),[](auto const&){},[](auto const&){});

    auto stock=packs.attachment({"tacz","stock_tactical_ar"});
    REQUIRE(stock!=nullptr);
    REQUIRE(stock->index.display.has_value());
    auto display=packs.attachmentDisplay(*stock->index.display);
    REQUIRE(display!=nullptr);
    REQUIRE(display->adapter.has_value());
    CHECK(*display->adapter=="ar_stock_adapter");

    pack::RenderAttachments installed{};
    installed[2]=pack::ResourceId{"tacz","stock_tactical_ar"};
    model::GunRenderState state;
    model::applyAttachmentRenderState(state,packs,installed);
    CHECK(state.attachments[2]);
    CHECK(state.adapterNodes[2]=="ar_stock_adapter");

    model::Bone adapterGroup;
    adapterGroup.name="attachment_adapter";
    model::Bone arAdapter;
    arAdapter.name="ar_stock_adapter";
    model::Bone otherAdapter;
    otherAdapter.name="ak_stock_adapter";

    model::Bone unnamedHelper;
    CHECK(model::gunVisibility(arAdapter,&adapterGroup,state)==model::Visit::Draw);
    CHECK(model::gunVisibility(otherAdapter,&adapterGroup,state)==model::Visit::Hide);
    CHECK(model::gunVisibility(unnamedHelper,&adapterGroup,state)==model::Visit::Draw);

    model::GunRenderState emptyState;
    model::applyAttachmentRenderState(emptyState,packs,{});
    CHECK(model::gunVisibility(arAdapter,&adapterGroup,emptyState)==model::Visit::Hide);
    CHECK(model::gunVisibility(unnamedHelper,&adapterGroup,emptyState)==model::Visit::Draw);
}
