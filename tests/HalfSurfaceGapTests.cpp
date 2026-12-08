#include <doctest/doctest.h>
#include <glm/gtc/packing.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include "model/PackedUV.h"
#include "model/GunModelRules.h"
#include "model/GunAlpha.h"
#include "pack/GunPackLoader.h"
#include "model/RigidGunModel.h"
#include "model/LocalMeshFrame.h"
#include "pack/GunPackParser.h"
using namespace tacz;
namespace {
float half(float p) { return glm::unpackHalf1x16(glm::packHalf1x16(p)); }
std::filesystem::path packPath(std::string version) {
    return std::filesystem::path(TACZ_PROJECT_DIR)/("_reference/TACZ-"+version+"/src/main/resources/assets/tacz/custom/tacz_default_gun");
}
glm::vec3 legacyOrigin(std::span<model::Vertex const> v) {
    glm::vec3 o(0); if (v.empty()) return o;
    auto lo=v.front().pos,hi=lo;
    for (auto const& p:v) { lo=glm::min(lo,p.pos); hi=glm::max(hi,p.pos); }
    for (int a=0;a<3;++a) {
        float c=(lo[a]+hi[a])*.5f;
        if (!std::isfinite(c) || std::abs(c)>1024 || std::abs(c)<=.125f || std::abs(c)<=4*(hi[a]-lo[a])) continue;
        float s=std::round(c*16)/16,before=0,after=0;
        for (auto const& p:v) { before=std::max(before,std::abs(half(p.pos[a])-p.pos[a])); after=std::max(after,std::abs(half(p.pos[a]-s)+s-p.pos[a])); }
        if (after<before*.5f) o[a]=s;
    }
    return o;
}
float halfStep(float p) {
    auto h=glm::packHalf1x16(std::abs(p));
    return glm::unpackHalf1x16(h+1)-glm::unpackHalf1x16(h);
}
}
TEST_CASE("All 54 and 70 production guns preserve ordered upload geometry and bone compensation") {
    nlohmann::json report;
    for (auto version:{"1.1.8","1.2.0"}) {
        pack::GunPackRegistry registry;
        std::vector<std::unique_ptr<pack::PackSource>> sources;
        sources.push_back(pack::openFolderPack(packPath(version)));
        registry.load(std::move(sources),[](auto const&){},[](auto const&){});
        REQUIRE(registry.guns().size()==(std::string(version)=="1.1.8" ? 54 : 70));
        auto& total=report[version]; total["guns"]=nlohmann::json::array();
        size_t oldCount=0,newCount=0,changed=0,improved=0,worse=0,changedOriginal=0,splitOriginal=0,oldVisibleTotal=0,newVisibleTotal=0;
        float maxOld=0,maxNew=0,maxRoundtrip=0,maxMatrix=0,maxWorse=0;
        for (auto const& [id,gun]:registry.guns()) {
            INFO(std::string(version) << " " << id.toString());
            REQUIRE(gun.index.display);
            auto display=registry.gunDisplay(*gun.index.display); REQUIRE(display); REQUIRE(display->model);
            auto bytes=registry.readFile(pack::assetPath(*display->model,"geo_models",".json")); REQUIRE(bytes);
            auto geo=model::parseGeoModel(pack::parseJsonText(*bytes));
            auto old=model::compileRigidGunModel(geo,false),now=model::compileRigidGunModel(geo);
            model::BoneFrame frame;
            model::evaluateBoneFrame(geo,now,{},[](auto const&,auto*){return model::Visit::Draw;},frame);
            model::BoneFrame visible;
            model::evaluateBoneFrame(geo,now,{},[](auto const& b,auto* p){return model::gunVisibility(b,p,{});},visible);
            size_t oldVisible=0,newVisible=0;
            for (auto const& g:old.groups) {
                changedOriginal+=model::localMeshOrigin(g.vertices)!=legacyOrigin(g.vertices);
                splitOriginal+=model::splitHalfPrecisionDomains(g).size()>1;
                oldVisible+=model::drawableRigidBone(visible,g.bone);
            }
            for (auto const& g:now.groups) newVisible+=model::drawableRigidBone(visible,g.bone);
            oldVisibleTotal+=oldVisible; newVisibleTotal+=newVisible;
            oldCount+=old.groups.size(); newCount+=now.groups.size();
            size_t oi=0,vi=0,gunChanged=0;
            float gunOld=0,gunNew=0;
            for (auto const& g:now.groups) {
                REQUIRE(oi<old.groups.size());
                auto const& before=old.groups[oi];
                CHECK(g.bone==before.bone); CHECK(g.illuminated==before.illuminated);
                CHECK(g.drawRun==before.drawRun);
                auto o=model::localMeshOrigin(g.vertices),previous=legacyOrigin(before.vertices);
                if (id.path=="hk416d" && g.bone==geo.find("bone")) {
                    CHECK(o.x==-.375f); // accepted side-lettering precision axis
                    CHECK(previous.x==o.x);
                }
                if (o!=previous) { ++changed; ++gunChanged; }
                float eold=0,enew=0,step=0;
                auto safe=model::packedRepeatUVQuads(g.vertices);
                auto local=g.vertices; for (auto& v:local) v.pos-=o;
                auto safeLocal=model::packedRepeatUVQuads(local);
                REQUIRE(safe.size()==safeLocal.size()); // subdivision/index order unchanged
                for (size_t i=0;i<safe.size();++i) {
                    CHECK(safe[i].uv==safeLocal[i].uv); CHECK(safe[i].normal==safeLocal[i].normal);
                    CHECK(glm::length(safeLocal[i].pos+o-safe[i].pos)<=1e-6f);
                    for (int a=0;a<3;++a) {
                        eold=std::max(eold,std::abs(half(safe[i].pos[a]-previous[a])+previous[a]-safe[i].pos[a]));
                        enew=std::max(enew,std::abs(half(safeLocal[i].pos[a])+o[a]-safe[i].pos[a]));
                        step=std::max(step,halfStep(safe[i].pos[a]-previous[a]));
                    }
                }
                for (auto const& p:g.vertices) {
                    REQUIRE(vi<before.vertices.size());
                    auto const& ref=before.vertices[vi++];
                    CHECK(p.pos==ref.pos); CHECK(p.uv==ref.uv); CHECK(p.normal==ref.normal);
                    maxRoundtrip=std::max(maxRoundtrip,glm::length((p.pos-o)+o-p.pos));
                    auto bone=frame.world[g.bone];
                    // Also exercise arbitrary rotated animated parents, not just rest pivots.
                    bone=glm::rotate(glm::translate(glm::mat4(1),{.13f,-.27f,.39f}),.73f,glm::normalize(glm::vec3(1,2,3)))*bone;
                    float delta=glm::length(model::localMeshMatrix(bone,o)*glm::vec4(p.pos-o,1)-bone*glm::vec4(p.pos,1));
                    maxMatrix=std::max(maxMatrix,delta); CHECK(delta<=1e-6f);
                    for (int a=0;a<3;++a) {
                        eold=std::max(eold,std::abs(half(p.pos[a]-previous[a])+previous[a]-p.pos[a]));
                        enew=std::max(enew,std::abs(half(p.pos[a]-o[a])+o[a]-p.pos[a]));
                        step=std::max(step,halfStep(p.pos[a]-previous[a]));
                    }
                }
                if (enew<eold) ++improved;
                if (enew>eold) { ++worse; maxWorse=std::max(maxWorse,enew-eold); }
                CHECK(enew<=eold+step+1e-7f);
                gunOld=std::max(gunOld,eold); gunNew=std::max(gunNew,enew);
                if (vi==before.vertices.size()) { ++oi; vi=0; }
            }
            CHECK(oi==old.groups.size()); CHECK(vi==0);
            maxOld=std::max(maxOld,gunOld); maxNew=std::max(maxNew,gunNew);
            total["guns"].push_back({{"id",id.toString()},{"oldGroups",old.groups.size()},{"newGroups",now.groups.size()},
                {"addedDrawsAllVisibility",now.groups.size()-old.groups.size()},{"changedOriginOutputGroups",gunChanged},
                {"oldDefaultVisibleDraws",oldVisible},{"newDefaultVisibleDraws",newVisible},
                {"oldMaxErrorBlocks",gunOld},{"newMaxErrorBlocks",gunNew}});
        }
        CHECK(maxRoundtrip<=1e-6f); CHECK(maxMatrix<=1e-6f);
        total["summary"]={{"oldGroups",oldCount},{"newGroups",newCount},{"addedGroups",newCount-oldCount},
            {"changedOriginOriginalGroups",changedOriginal},{"splitOriginalGroups",splitOriginal},
            {"oldDefaultVisibleDraws",oldVisibleTotal},{"newDefaultVisibleDraws",newVisibleTotal},
            {"changedOriginOutputGroups",changed},{"improvedOutputGroups",improved},{"worseOutputGroups",worse},
            {"maxWorseningBlocks",maxWorse},{"oldMaxErrorBlocks",maxOld},{"newMaxErrorBlocks",maxNew},
            {"maxRoundtripBlocks",maxRoundtrip},{"maxMatrixErrorBlocks",maxMatrix}};
        std::cout << "[half regression] " << version << " " << total["summary"].dump() << '\n';
    }
    std::ofstream(std::filesystem::path(TACZ_PROJECT_DIR)/"build/half-regression.json") << report.dump(2) << '\n';
}
TEST_CASE("Half precision partitions retain ties non-axis faces and exact ordered quads") {
    model::RigidGunGroup g{7,true,{},3};
    auto quad=[&](float z) {
        for (auto p:{glm::vec3(0,0,z),glm::vec3(1,0,z),glm::vec3(1,1,z),glm::vec3(0,1,z)})
            g.vertices.push_back({p,{p.x,p.y},{0,0,1}});
    };
    quad(-.046875f); quad(.28125f); quad(.28128126f); quad(-.0468625f);
    auto parts=model::splitHalfPrecisionDomains(g);
    CHECK(parts.size()>1);
    size_t index=0;
    for (auto const& p:parts) {
        CHECK(p.bone==7); CHECK(p.illuminated);
        auto o=model::localMeshOrigin(p.vertices);
        for (auto const& v:p.vertices) {
            CHECK(v.pos==g.vertices[index].pos); CHECK(v.uv==g.vertices[index].uv); CHECK(v.normal==g.vertices[index++].normal);
            for (auto scale:{glm::vec3(-1,2,.7f),glm::vec3(0),glm::vec3(1,2,0)}) {
                auto bone=glm::scale(glm::rotate(glm::translate(glm::mat4(1),{.1f,-.2f,.3f}),.7f,glm::vec3(0,1,0)),scale);
                CHECK(glm::length(model::localMeshMatrix(bone,o)*glm::vec4(v.pos-o,1)-bone*glm::vec4(v.pos,1))<1e-6f);
            }
        }
    }
    CHECK(index==g.vertices.size());
    std::array<uint8_t,16> rgba{255,255,255,255,255,255,255,0,255,255,255,127,255,255,255,255};
    auto classes=model::rigidGroupAlpha(parts,rgba,2,2);
    for (auto c:classes) CHECK(c==model::groupAlpha(g.vertices,rgba,2,2));
    auto phaseParts=parts;
    REQUIRE(phaseParts.size()>=2);
    std::vector<uint8_t> texture(16*16*4,255);
    texture[(12*16+12)*4+3]=127;
    for (size_t i=0;i<phaseParts.size();++i) for (auto& v:phaseParts[i].vertices) v.uv=glm::vec2(i==0 ? .25f : .75f);
    CHECK(model::groupAlpha(phaseParts[0].vertices,texture,16,16)==model::AlphaClass::Opaque);
    auto phases=model::rigidGroupAlpha(phaseParts,texture,16,16);
    for (auto c:phases) CHECK(c==model::AlphaClass::Fractional); // opaque subset must NOT move phase
    g.vertices.clear(); quad(.28125f); quad(.28125f); quad(-.046875f);
    CHECK(model::splitHalfPrecisionDomains(g).size()==1); // exact source ties retained
    for (size_t i=0;i<g.vertices.size();++i) g.vertices[i].pos.z+=g.vertices[i].pos.x*.13f;
    CHECK(model::splitHalfPrecisionDomains(g).size()==1); // oblique planes left alone
}
TEST_CASE("Local mesh origins reject nonfinite data and excessive centers without moving geometry") {
    std::array<model::Vertex,2> v{{{{2048,0,0},{},{}},{{2048.01f,0,0},{},{}}}};
    CHECK(model::localMeshOrigin(v)==glm::vec3(0));
    v[0].pos.x=std::numeric_limits<float>::quiet_NaN();
    CHECK(model::localMeshOrigin(v)==glm::vec3(0));
    v[0].pos.x=std::numeric_limits<float>::infinity();
    CHECK(model::localMeshOrigin(v)==glm::vec3(0));
}
namespace {
// Isolate an authored face using the SAME loader, then locate all four exact
// folded vertices in the complete production upload stream (including helpers).
std::array<float,4> facePlane(nlohmann::json source,std::string const& bone,int cube,std::string const& face,int axis) {
    auto full=model::parseGeoModel(source);
    for (auto& b:source["minecraft:geometry"][0]["bones"]) {
        if (b["name"]!=bone) { b.erase("cubes"); continue; }
        auto c=b["cubes"][cube];
        auto uv=c["uv"][face]; c["uv"]=nlohmann::json{{face,uv}};
        b["cubes"]=nlohmann::json::array({c});
    }
    auto isolated=model::compileRigidGunModel(model::parseGeoModel(source));
    auto rigid=model::compileRigidGunModel(full);
    REQUIRE(isolated.groups.size()==1);
    auto const& target=isolated.groups[0].vertices;
    REQUIRE(target.size()==4);
    int matches=0;
    std::array<float,4> result{};
    for (auto const& g:model::compileRigidGunModel(full,false).groups) if (g.bone==full.find(bone)) {
        auto o=legacyOrigin(g.vertices);
        for (size_t i=0;i+4<=g.vertices.size();i+=4) if (g.vertices[i].pos==target[0].pos && g.vertices[i].uv==target[0].uv)
            result[3]=half(target[0].pos[axis]-o[axis])+o[axis];
    }
    for (auto const& g:rigid.groups) if (g.bone==full.find(bone)) {
        auto o=model::localMeshOrigin(g.vertices);
        for (size_t i=0;i+4<=g.vertices.size();i+=4) {
            bool same=true;
            for (int k=0;k<4;++k) same &= g.vertices[i+k].pos==target[k].pos && g.vertices[i+k].uv==target[k].uv;
            if (!same) continue;
            ++matches;
            result[0]=target[0].pos[axis]; result[1]=half(target[0].pos[axis]-o[axis])+o[axis]; result[2]=o[axis];
            for (int k=0;k<4;++k) CHECK(target[k].pos[axis]==doctest::Approx(result[0]).epsilon(1e-6));
        }
    }
    REQUIRE(matches==1);
    return result;
}
}
TEST_CASE("Production AK12 and PKM upload groups preserve authored small surface gaps under half packing") {
    struct Pair { char const* gun; char const* bone; int a,b; char const* face; int axis; };
    for (auto p: {Pair{"ak12","group23",0,2,"west",0},
        {"ak12","group23",15,34,"west",0},{"ak12","group23",17,34,"west",0},
        {"pkm","box",18,23,"north",2},{"pkm","box",18,34,"north",2},
        {"pkm","box",18,24,"south",2},{"pkm","box",18,35,"south",2},
        {"pkm","box",23,24,"south",2},{"pkm","box",34,35,"south",2}}) {
        INFO(std::string(p.gun) << "/" << std::string(p.bone) << " " << p.a << "/" << p.b << "." << std::string(p.face));
        std::ifstream file(packPath("1.2.0")/(std::string("assets/tacz/geo_models/gun/")+p.gun+"_geo.json"));
        REQUIRE(file.good());
        auto source=nlohmann::json::parse(file);
        auto a=facePlane(source,p.bone,p.a,p.face,p.axis),b=facePlane(source,p.bone,p.b,p.face,p.axis);
        float gap=std::abs(a[0]-b[0]),packed=std::abs(a[1]-b[1]);
        INFO("gap=" << gap << " packed=" << packed << " origins=" << a[2] << "," << b[2]);
        CHECK(gap>0);
        CHECK(a[3]==b[3]); // retained 0.4.35 reference reproduces the collapse
        CHECK(packed>0);
        auto step=[](float p) { auto h=glm::packHalf1x16(std::abs(p)); return half(std::abs(p))==0 ? std::ldexp(1.f,-24) : glm::unpackHalf1x16(h+1)-glm::unpackHalf1x16(h); };
        CHECK(std::abs(packed-gap)<=std::max(step(a[0]-a[2]),step(b[0]-b[2]))+1e-7f);
        std::cout << "[half gap] " << p.gun << "/" << p.bone << " " << p.a << "/" << p.b << "." << p.face
            << " originalBlocks=" << gap << " oldBlocks=" << std::abs(a[3]-b[3]) << " newBlocks=" << packed
            << " origins=" << a[2] << "," << b[2] << '\n';
    }
}
