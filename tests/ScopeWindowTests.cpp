#include <doctest/doctest.h>
#include <glm/gtc/matrix_transform.hpp>
#include <filesystem>
#include <iostream>
#include <chrono>
#include "model/ScopeWindow.h"
#include "model/MuzzleFlash.h"
#include "model/ScopePerformance.h"
#include "model/RigidGunModel.h"
#include "model/AttachmentPlacement.h"
#include "model/GunModelRules.h"
#include "model/Aiming.h"
#include "model/PackedUV.h"
#include "model/TextShow.h"
#include "gun/AttachmentEffects.h"
#include "gun/Melee.h"
#include "pack/AttachmentAssets.h"
#include "pack/GunPackParser.h"

using namespace tacz;
namespace tacz::model::scope::reference {
Cut subtract(std::span<Vertex const>,glm::mat4 const&,Window const&);
}
namespace {
using namespace model::scope;
Polygon square(double a,double b) { return {{a,a},{b,a},{b,b},{a,b}}; }
double area(Polygon const& p) {
    double a=0;
    for (size_t i=0;i<p.size();++i) a+=p[i].x*p[(i+1)%p.size()].y-p[i].y*p[(i+1)%p.size()].x;
    return std::abs(a)*.5;
}
double area(Window const& w) { double a=0; for (auto const& p:w) a+=area(p); return a; }
std::vector<model::Vertex> quad(float z=.5f) {
    return {{{-1,-1,z},{0,0},{0,0,1}},{{1,-1,z},{1,0},{0,0,1}},
        {{1,1,z},{1,1},{0,0,1}},{{-1,1,z},{0,1},{0,0,1}}};
}
double meshArea(std::vector<model::Vertex> const& v) { return area(projectQuads(v,glm::mat4(1))); }
}
TEST_CASE("Scope polygon intersection and difference conserve area table") {
    struct Case { Polygon mask; double intersection; };
    for (auto const& c:std::vector<Case>{{{},0},{square(2,3),0},{square(-2,2),4},
        {square(-.5,.5),1},{square(0,2),1},{{{-1,-1},{1,-1},{1,1}},2},
        {{{-1,-1},{-1,1},{1,1},{1,-1}},4},{{{0,0},{0,0},{0,0}},0}}) {
        CAPTURE(c.intersection);
        auto intersection=intersect(square(-1,1),c.mask);
        auto diff=difference(square(-1,1),c.mask);
        CHECK(area(intersection)==doctest::Approx(c.intersection));
        CHECK(area(diff)==doctest::Approx(4-c.intersection));
    }
}
TEST_CASE("Scope CPU triangle difference preserves local UV and normal attributes") {
    for (auto mask:Window{square(-.5,.5),square(0,2),square(-2,2),square(2,3)}) {
        auto c=subtract(quad(),glm::mat4(1),{mask});
        CHECK(meshArea(c.untouched)+meshArea(c.clipped)==doctest::Approx(4-area(intersect(square(-1,1),mask))));
        for (auto const* v:{&c.untouched,&c.clipped}) for (auto const& p:*v) {
            CHECK(p.uv.x==doctest::Approx((p.pos.x+1)*.5));
            CHECK(p.uv.y==doctest::Approx((p.pos.y+1)*.5));
            CHECK(p.normal==glm::vec3(0,0,1));
        }
    }
}
TEST_CASE("Scope overlapping ocular polygons subtract union once") {
    auto a=subtract(quad(),glm::mat4(1),{square(-.5,.5),square(-.5,.5)});
    CHECK(meshArea(a.untouched)+meshArea(a.clipped)==doctest::Approx(3));
}
TEST_CASE("Scope empty window leaves triangles and all cover removes triangles") {
    auto empty=subtract(quad(),glm::mat4(1),{});
    CHECK(empty.stats.intersecting==0); CHECK(empty.clipped.empty()); CHECK(meshArea(empty.untouched)==doctest::Approx(4));
    auto full=subtract(quad(),glm::mat4(1),{square(-2,2)});
    CHECK(full.untouched.empty()); CHECK(full.clipped.empty()); CHECK(full.stats.intersecting==2);
}
TEST_CASE("Scope degenerate triangles do not emit invalid faces") {
    auto v=quad(); for (auto& p:v) p.pos={0,0,.5};
    auto c=subtract(v,glm::mat4(1),{square(-1,1)});
    CHECK(c.clipped.empty()); CHECK(c.untouched.empty()); CHECK(projectQuads(v,glm::mat4(1)).empty());
}
TEST_CASE("Scope w nonpositive and behind near plane are rejected before division") {
    for (float z:{-1.f,0.f}) {
        auto projection=glm::mat4(1); projection[3][3]=z;
        auto c=subtract(quad(),projection,{square(-1,1)});
        CHECK(c.clipped.empty()); CHECK(c.untouched.empty()); CHECK(projectQuads(quad(),projection).empty());
    }
    CHECK(projectQuads(quad(-.5),glm::mat4(1)).empty());
}
TEST_CASE("Scope triangles crossing near plane retain finite UVs and valid depth") {
    auto v=quad(); v[0].pos.z=v[3].pos.z=-.5;
    auto c=subtract(v,glm::mat4(1),{});
    CHECK(meshArea(c.clipped)==doctest::Approx(2));
    for (auto const& p:c.clipped) { CHECK(p.pos.z>=-1e-6); CHECK(std::isfinite(p.uv.x)); CHECK(p.uv.x==doctest::Approx((p.pos.x+1)*.5)); }
}
TEST_CASE("Scope mixed positive and negative w clips before perspective division") {
    auto v=quad(0);
    auto m=glm::mat4(1); m[0][3]=1; m[3][3]=.2; m[3][2]=.05;
    auto c=subtract(v,m,{});
    REQUIRE_FALSE(c.clipped.empty());
    for (auto const& p:c.clipped) {
        auto clip=m*glm::vec4(p.pos,1);
        CHECK(clip.w>=.05f-1e-6f); CHECK(clip.z>=0);
        CHECK(p.uv.x==doctest::Approx((p.pos.x+1)*.5));
        CHECK(p.uv.y==doctest::Approx((p.pos.y+1)*.5));
    }
}
TEST_CASE("Scope perspective intersections use homogeneous interpolation") {
    auto v=quad(); v[0].pos.z=v[3].pos.z=.2; v[1].pos.z=v[2].pos.z=.8;
    auto projection=glm::mat4(1); projection[2][3]=1;
    auto c=subtract(v,projection,{square(-.25,.25)});
    REQUIRE_FALSE(c.clipped.empty());
    for (auto const& p:c.clipped) {
        CHECK(p.uv.x==doctest::Approx((p.pos.x+1)*.5));
        CHECK(p.uv.y==doctest::Approx((p.pos.y+1)*.5));
        CHECK(p.pos.z==doctest::Approx(.5+.3*p.pos.x));
    }
}
TEST_CASE("Scope animated off-axis clipping keeps perspective UV across moving window") {
    auto projection=glm::perspectiveRH_ZO(glm::radians(70.f),16.f/9.f,.05f,100.f);
    for (float angle:{-.65f,0.f,.65f}) for (float x:{-.2f,0.f,.2f}) {
        auto mv=glm::rotate(glm::translate(glm::mat4(1),{x,.1f,-2}),angle,glm::vec3(0,1,0));
        auto clip=projection*mv;
        auto mask=square(-.15,.15);
        auto c=subtract(quad(0),clip,{mask});
        for (auto const* output:{&c.untouched,&c.clipped}) {
            for (auto const& v:*output) {
                CHECK(v.uv.x==doctest::Approx((v.pos.x+1)*.5));
                CHECK(v.uv.y==doctest::Approx((v.pos.y+1)*.5));
            }
            for (auto const& p:projectQuads(*output,clip)) CHECK(area(intersect(p,mask))<1e-7);
        }
    }
}
TEST_CASE("Scope eye box uses Java origin radius and ninety view-space segments") {
    auto projection=glm::mat4(1); projection[2][3]=-1; projection[3][3]=0;
    CHECK(eyeBox({0,0,0},projection,0).empty());
    for (float p:{.25f,.5f,1.f}) {
        auto circle=eyeBox({.001f,.002f,-1},projection,p);
        REQUIRE(circle.size()==90);
        CHECK(circle[0].x==doctest::Approx(.016+80*p/90));
        CHECK(circle[0].y==doctest::Approx(.032));
    }
}
TEST_CASE("Scope invalid projection safely yields empty contour") {
    auto m=glm::mat4(1); m[0][0]=std::numeric_limits<float>::quiet_NaN();
    CHECK(projectQuads(quad(),m).empty());
}
TEST_CASE("Scope window intersection handles empty eye box") {
    CHECK(intersect(Window{square(-1,1)},Polygon{}).empty());
    CHECK(area(intersect(Window{square(-1,1)},square(0,2)))==doctest::Approx(1));
}
TEST_CASE("Scope ACOG reference restores ocular0 and classifies body without deleting subtrees") {
    auto root=std::filesystem::path(TACZ_PROJECT_DIR)/"_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(pack::openFolderPack(root));
    pack::GunPackRegistry packs; packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    auto loaded=pack::loadAttachmentAssets(packs,{"tacz","scope_acog_ta31"});
    auto& geo=loaded.model;
    for (auto name:{"ocular0","frustum_1","frustum_2","octagon12","bone7","red_illuminated"}) {
        int bone=geo.find(name); REQUIRE(bone>=0); CHECK(part(geo,bone)==Part::Body);
        CHECK(acogVisibility(geo.bones[bone],nullptr)==model::Visit::Draw);
    }
    CHECK(part(geo,geo.find("ocular"))==Part::Ocular);
    CHECK(part(geo,geo.find("ocular_ring"))==Part::Ring);
    CHECK(part(geo,geo.find("division2"))==Part::Division);
    CHECK(part(geo,geo.find("red_illuminated"))==Part::Body);
    CHECK(isIlluminatedBone(geo, geo.find("division_illuminated")));
}
TEST_CASE("Scope scope_pos scope_view inverse matches independent attachment placement") {
    auto g=pack::parseJsonText(R"({"minecraft:geometry":[{"description":{"texture_width":16,"texture_height":16},"bones":[{"name":"root","pivot":[1,2,3],"rotation":[0,20,0]},{"name":"scope_pos","parent":"root","pivot":[2,4,5]}]}]})");
    auto a=pack::parseJsonText(R"({"minecraft:geometry":[{"description":{"texture_width":16,"texture_height":16},"bones":[{"name":"scope_view","pivot":[0,1.825,10]}]}]})");
    g["format_version"]="1.12.0"; a["format_version"]="1.12.0";
    auto gun=model::parseGeoModel(g),attachment=model::parseGeoModel(a);
    glm::mat4 path(1); for (int i:gun.path(gun.find("scope_pos"))) path*=model::partTransform(gun.bones[i]);
    auto result=aimInverse(gun,attachment)*glm::translate(glm::mat4(1),{0,-1.5f,0})*path
        *glm::translate(glm::mat4(1),{0,-1.5f,0})*model::partTransform(attachment.bones[0]);
    // Each positioning inverse maps its root-relative path to +1.5 before hand conjugation.
    for (int axis=0;axis<3;++axis) CHECK(result[3][axis]==doctest::Approx(0).epsilon(1e-5));
}
TEST_CASE("Scope conservative group rejection caches distant groups and clips near crossings") {
    CHECK(disjoint(quad(),glm::mat4(1),{square(2,3)}));
    CHECK(disjoint(quad(),glm::mat4(1),{}));
    CHECK_FALSE(disjoint(quad(),glm::mat4(1),{square(-.25,.25)}));
    CHECK_FALSE(disjoint(quad(-.5),glm::mat4(1),{}));
    auto m=glm::mat4(1); m[3][3]=-1;
    CHECK_FALSE(disjoint(quad(),m,{}));
}

TEST_CASE("Scope upload batch preserves fragments attributes origins and range order table") {
    for (auto const& mask:Window{Polygon{},square(-.5,.5),square(-2,2),square(2,3)})
        for (bool nearCrossing:{false,true}) {
            auto source=quad(); if (nearCrossing) source[0].pos.z=source[3].pos.z=-.5f;
            auto cut=subtract(source,glm::mat4(1),mask.empty() ? Window{} : Window{mask});
            Batch batch;
            batch.append(3,cut.untouched,{.125f,0,0});
            batch.append(3,cut.clipped,{0,.25f,0});
            size_t cursor=0;
            for (auto const& range:batch.ranges) {
                CHECK(range.first==cursor); CHECK(range.group==3);
                auto const& expected=range.origin.x!=0 ? cut.untouched : cut.clipped;
                CHECK(range.count==expected.size());
                for (size_t i=0;i<range.count;++i) {
                    auto actual=batch.vertices[range.first+i]; actual.pos+=range.origin;
                    CHECK(glm::length(actual.pos-expected[i].pos)<1e-7f);
                    CHECK(actual.uv==expected[i].uv); CHECK(actual.normal==expected[i].normal);
                }
                cursor+=range.count;
            }
            CHECK(cursor==batch.vertices.size()); CHECK(reusable(batch,batch));
        }
}
TEST_CASE("Scope performance defaults to safe per-group submissions and validates experimental opt-in") {
    PerformanceMode mode;
    CHECK_FALSE(mode.mergedRanges());
    CHECK_FALSE(mode.set(-1)); CHECK_FALSE(mode.mergedRanges());
    CHECK_FALSE(mode.set(2)); CHECK_FALSE(mode.mergedRanges());
    CHECK(mode.set(1)); CHECK(mode.mergedRanges());
    CHECK_FALSE(mode.set(3)); CHECK(mode.mergedRanges());
    CHECK(mode.set(0)); CHECK_FALSE(mode.mergedRanges());
    PerformanceMode nextSession; CHECK_FALSE(nextSession.mergedRanges());
}
TEST_CASE("Scope upload reuse has zero tolerance even within a tenth pixel") {
    Batch batch; batch.append(0,quad(),{0,0,0});
    for (float pixels:{0.f,.025f,.099f,.101f,.25f,1.f}) {
        auto changed=batch;
        changed.vertices[0].pos.x+=pixels*2/1920;
        CAPTURE(pixels);
        CHECK(reusable(batch,changed)==(pixels==0));
    }
    auto changed=batch; changed.ranges[0].origin.x=.0625f;
    CHECK_FALSE(reusable(batch,changed));
    changed=batch; changed.vertices[0].uv.x+=.01f; CHECK_FALSE(reusable(batch,changed));
    changed=batch; changed.vertices[0].normal.x+=.01f; CHECK_FALSE(reusable(batch,changed));
}
TEST_CASE("Scope upload batch coalesces only contiguous ranges sharing local frame") {
    Batch batch;
    batch.append(0,quad(),{0,0,0}); batch.append(0,quad(),{0,0,0});
    batch.append(1,quad(),{0,0,0}); batch.append(1,quad(),{.0625f,0,0});
    REQUIRE(batch.ranges.size()==3);
    CHECK(batch.ranges[0].count==8); CHECK(batch.ranges[1].first==8); CHECK(batch.ranges[2].first==12);
    batch.append(2,{},{}); CHECK(batch.ranges.size()==3);
}
TEST_CASE("Scope optimized clipping matches frozen 0.4.85 reference table") {
    for (auto const& mask:std::vector<Window>{{},{square(-.5,.5)},{square(-2,2)},
        {square(2,3)},{square(-.5,.5),square(-.5,.5)},{{{0,0},{0,0},{0,0}}},
        {{{-1,-1},{-1,1},{1,1},{1,-1}}}})
        for (int scenario=0;scenario<5;++scenario) {
            auto source=quad(); auto matrix=glm::mat4(1);
            if (scenario==1) source[0].pos.z=source[3].pos.z=-.5f;
            if (scenario==2) for (auto& v:source) v.pos={0,0,.5};
            if (scenario==3) { matrix[0][3]=1; matrix[3][3]=.2; matrix[3][2]=.05; }
            if (scenario==4) matrix[3][3]=-1;
            auto expected=reference::subtract(source,matrix,mask),actual=subtract(source,matrix,mask);
            CAPTURE(scenario);
            CHECK(actual.stats.triangles==expected.stats.triangles);
            CHECK(actual.stats.intersecting==expected.stats.intersecting);
            CHECK(actual.affected==expected.affected);
            for (auto pair:{std::pair{&actual.untouched,&expected.untouched},std::pair{&actual.clipped,&expected.clipped}}) {
                REQUIRE(pair.first->size()==pair.second->size());
                for (size_t i=0;i<pair.first->size();++i) {
                    CHECK((*pair.first)[i].pos==(*pair.second)[i].pos);
                    CHECK((*pair.first)[i].uv==(*pair.second)[i].uv);
                    CHECK((*pair.first)[i].normal==(*pair.second)[i].normal);
                }
            }
        }
}

TEST_CASE("Scope real AK47 ACOG projection opens world and preserves external body through ADS") {
    auto root=std::filesystem::path(TACZ_PROJECT_DIR)/"_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(pack::openFolderPack(root));
    pack::GunPackRegistry packs; packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    auto const* gunEntry=packs.gun({"tacz","ak47"}); REQUIRE(gunEntry); REQUIRE(gunEntry->index.display);
    auto const* display=packs.gunDisplay(*gunEntry->index.display); REQUIRE(display); REQUIRE(display->model);
    auto text=packs.readFile(pack::assetPath(*display->model,"geo_models",".json")); REQUIRE(text);
    auto gun=model::parseGeoModel(pack::parseJsonText(*text));
    auto asset=pack::loadAttachmentAssets(packs,{"tacz","scope_acog_ta31"});
    auto rigid=model::compileRigidGunModel(gun),attachment=model::compileRigidGunModel(asset.model);
    model::BoneFrame gf,af;
    model::GunRenderState state; state.attachments[0]=true;
    model::evaluateBoneFrame(gun,rigid,{},[&](auto const& b,auto const* p){return model::gunVisibility(b,p,state);},gf);
    model::evaluateBoneFrame(asset.model,attachment,{},acogVisibility,af);
    auto idle=model::positioningInverse(gun,gun.path(gun.find("idle_view")));
    auto mount=model::attachmentPlacement(gf.world[gun.find("scope_pos")]);
    auto projection=glm::perspectiveRH_ZO(glm::radians(30.f),16.f/9.f,.05f,1000.f);
    std::vector<std::vector<model::Vertex>> gunSource,attachmentSource;
    for (auto const& g:rigid.groups) gunSource.push_back(model::packedRepeatUVQuads(g.vertices));
    for (auto const& g:attachment.groups) attachmentSource.push_back(model::packedRepeatUVQuads(g.vertices));
    for (float p:{0.f,.25f,.5f,1.f}) {
        CAPTURE(p);
        auto mv=model::firstPersonAimTransform(idle,aimInverse(gun,asset.model),p);
        Window ocular;
        for (auto const& g:attachment.groups) if (part(asset.model,g.bone)==Part::Ocular) {
            auto o=projectQuads(g.vertices,projection*mv*mount*af.world[g.bone]);
            ocular.insert(ocular.end(),o.begin(),o.end());
        }
        REQUIRE_FALSE(ocular.empty());
        auto origin=mv*mount*af.world[asset.model.find("ocular")]*glm::vec4(0,0,0,1);
        auto w=intersect(ocular,eyeBox(glm::vec3(origin),projection,p));
        if (p==0) CHECK(w.empty());
        if (p==1) { REQUIRE_FALSE(w.empty()); CHECK(area(w)==doctest::Approx(area(ocular)).epsilon(1e-4)); }
        size_t bodyAffected=0,bodyRemaining=0,black=0,gunAffected=0,gunTriangles=0;
        for (auto const& g:attachment.groups) {
            auto kind=part(asset.model,g.bone);
            if (kind!=Part::Body && kind!=Part::Ocular) continue;
            auto clip=projection*mv*mount*af.world[g.bone];
            auto c=subtract(model::packedRepeatUVQuads(g.vertices),clip,kind==Part::Body ? ocular : w);
            auto old=reference::subtract(model::packedRepeatUVQuads(g.vertices),clip,kind==Part::Body ? ocular : w);
            REQUIRE(c.untouched.size()==old.untouched.size()); REQUIRE(c.clipped.size()==old.clipped.size());
            for (auto pair:{std::pair{&c.untouched,&old.untouched},std::pair{&c.clipped,&old.clipped}})
                for (size_t j=0;j<pair.first->size();++j) {
                    CHECK((*pair.first)[j].pos==(*pair.second)[j].pos);
                    CHECK((*pair.first)[j].uv==(*pair.second)[j].uv);
                    CHECK((*pair.first)[j].normal==(*pair.second)[j].normal);
                }
            if (kind==Part::Body) { bodyAffected+=c.stats.intersecting; bodyRemaining+=c.stats.output; }
            else black+=c.stats.output;
            // Every emitted fragment lies outside all masks; no centroid/bone-only rejection.
            for (auto const* output:{&c.untouched,&c.clipped}) for (auto const& polygon:projectQuads(*output,clip))
                for (auto const& mask:kind==Part::Body ? ocular : w) CHECK(area(intersect(polygon,mask))<2e-6);
        }
        CHECK(bodyAffected>0); CHECK(bodyRemaining>0);
        if (p==0) CHECK(black>0);
        if (p==1) CHECK(black==0);
        size_t gunRemaining=0;
        for (auto const& g:rigid.groups) if (model::drawableRigidBone(gf,g.bone)) {
            auto clip=projection*mv*gf.world[g.bone];
            auto c=subtract(model::packedRepeatUVQuads(g.vertices),clip,w); gunRemaining+=c.stats.output;
            auto old=reference::subtract(model::packedRepeatUVQuads(g.vertices),clip,w);
            REQUIRE(c.untouched.size()==old.untouched.size()); REQUIRE(c.clipped.size()==old.clipped.size());
            for (auto pair:{std::pair{&c.untouched,&old.untouched},std::pair{&c.clipped,&old.clipped}})
                for (size_t j=0;j<pair.first->size();++j) {
                    CHECK((*pair.first)[j].pos==(*pair.second)[j].pos);
                    CHECK((*pair.first)[j].uv==(*pair.second)[j].uv);
                    CHECK((*pair.first)[j].normal==(*pair.second)[j].normal);
                }
            gunAffected+=c.stats.intersecting; gunTriangles+=c.stats.triangles;
            for (auto const* output:{&c.untouched,&c.clipped}) for (auto const& polygon:projectQuads(*output,clip))
                for (auto const& mask:w) CHECK(area(intersect(polygon,mask))<2e-6);
        }
        CHECK(gunRemaining>0);
        std::cout << "[scope-offline] AK47 ACOG p=" << p << " ocularPolygons=" << ocular.size()
            << " windowPolygons=" << w.size() << " bodyAffected=" << bodyAffected << " bodyOutput=" << bodyRemaining
            << " blackOutput=" << black << " gunTriangles=" << gunTriangles << " gunAffected=" << gunAffected
             << " gunOutput=" << gunRemaining << " (CPU reference only, not upload/GPU timing)\n";
        // Timed section contains only the renderer's conservative bounds + pure clipping.
        // Pack loading, UV splitting, test assertions and GPU work are deliberately outside it.
        double boundsMs=0,clipMs=0,maxMs=0,referenceMs=0; size_t checksum=0,referenceChecksum=0;
        constexpr int iterations=24;
        for (int iteration=0;iteration<iterations;++iteration) {
            auto frameStart=std::chrono::steady_clock::now();
            auto measure=[&](auto const& groups,auto const& source,auto const& bones,bool isAttachment) {
                for (size_t i=0;i<groups.size();++i) {
                    auto const& g=groups[i];
                    if (!model::drawableRigidBone(bones,g.bone)) continue;
                    auto kind=isAttachment ? part(asset.model,g.bone) : Part::Physical;
                    if (kind==Part::Hidden) continue;
                    auto const& mask=kind==Part::Body ? ocular : isAttachment && kind!=Part::Ocular ? Window{} : w;
                    auto matrix=projection*mv*(isAttachment ? mount : glm::mat4(1))*bones.world[g.bone];
                    auto start=std::chrono::steady_clock::now();
                    bool distant=disjoint(source[i],matrix,mask);
                    boundsMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
                    if (distant) { checksum+=source[i].size(); referenceChecksum+=source[i].size(); continue; }
                    start=std::chrono::steady_clock::now();
                    auto cut=subtract(source[i],matrix,mask);
                    clipMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
                    checksum+=cut.untouched.size()+cut.clipped.size();
                    start=std::chrono::steady_clock::now();
                    auto original=reference::subtract(source[i],matrix,mask);
                    referenceMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
                    referenceChecksum+=original.untouched.size()+original.clipped.size();
                }
            };
            measure(rigid.groups,gunSource,gf,false); measure(attachment.groups,attachmentSource,af,true);
            maxMs=std::max(maxMs,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-frameStart).count());
        }
        CHECK(checksum==referenceChecksum);
        std::cout << "[scope-bench] AK47 ACOG p=" << p << " N=" << iterations << " boundsMean=" << boundsMs/iterations
            << " clipMean=" << clipMs/iterations << " referenceClipMean=" << referenceMs/iterations
            << " pairedFrameMax=" << maxMs << " ms checksum=" << checksum << " referenceChecksum=" << referenceChecksum
            << " GPU-unavailable (paired frame includes old and new clipping)\n";
    }
}

TEST_CASE("Scope lens window excludes overlapping first-person muzzle flash quads") {
    auto verts=model::muzzle::slotVertices();
    auto layer=model::muzzle::layerTransform(1.f,25.0,35.f,false);
    auto clip=glm::translate(glm::mat4(1),{0.f,0.f,0.5f})*layer;
    auto fullPolys=projectQuads(verts,clip);
    REQUIRE(fullPolys.size()==1);
    double fullArea=area(fullPolys);
    REQUIRE(fullArea>0.01);

    Window covering{square(-0.8,0.8)};
    CHECK_FALSE(disjoint(verts,clip,covering));
    auto hidden=subtract(verts,clip,covering);
    CHECK(hidden.untouched.empty());
    CHECK(hidden.clipped.empty());

    Window partial{square(0.0,0.8)};
    CHECK_FALSE(disjoint(verts,clip,partial));
    auto cut=subtract(verts,clip,partial);
    double remainingArea=area(projectQuads(cut.untouched,clip))+area(projectQuads(cut.clipped,clip));
    double expectedArea=fullArea-area(intersect(fullPolys,partial[0]));
    CHECK(remainingArea==doctest::Approx(expectedArea));
    for (auto const* list:{&cut.untouched,&cut.clipped}) {
        for (auto const& v:*list) {
            CHECK(v.uv.x>=-1e-5f);
            CHECK(v.uv.x<=1.f+1e-5f);
            CHECK(v.uv.y>=-1e-5f);
            CHECK(v.uv.y<=1.f+1e-5f);
        }
    }

    Window outside{square(1.5,2.0)};
    CHECK(disjoint(verts,clip,outside));
    auto untouched=subtract(verts,clip,outside);
    CHECK(untouched.clipped.empty());
    CHECK(area(projectQuads(untouched.untouched,clip))==doctest::Approx(fullArea));
}

TEST_CASE("Scope non-scope OEM sight resolves scope_view bone and centers HK416D sight line") {
    auto root=std::filesystem::path(TACZ_PROJECT_DIR)/"_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(pack::openFolderPack(root));
    pack::GunPackRegistry packs; packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    auto const* gunEntry=packs.gun({"tacz","hk416d"}); REQUIRE(gunEntry); REQUIRE(gunEntry->index.display);
    auto const* gunDisplay=packs.gunDisplay(*gunEntry->index.display); REQUIRE(gunDisplay); REQUIRE(gunDisplay->model);
    auto gunText=packs.readFile(pack::assetPath(*gunDisplay->model,"geo_models",".json")); REQUIRE(gunText);
    auto gun=model::parseGeoModel(pack::parseJsonText(*gunText));

    auto const* attEntry=packs.attachment({"tacz","oem_sight_hk"}); REQUIRE(attEntry); REQUIRE(attEntry->index.display);
    auto const* attDisplay=packs.attachmentDisplay(*attEntry->index.display); REQUIRE(attDisplay);
    CHECK_FALSE(attDisplay->scope);
    CHECK(attDisplay->sight);

    auto att=pack::loadAttachmentAssets(packs,{"tacz","oem_sight_hk"});
    int const viewBone=scopeViewBone(att.model,attDisplay->views);
    REQUIRE(viewBone>=0);
    CHECK(att.model.bones[viewBone].name=="scope_view");

    // Verify full ADS placement T(0,1.5,0)*Rz(180)*T(0,1.5,0)*aimInverse*T(0,-1.5,0) places OEM scope_view at origin (0,0,0)
    // and places fore_sight_illuminated center directly on the optical axis (x=0, y=0).
    glm::mat4 scopePos(1.f);
    for (int i:gun.path(gun.find("scope_pos"))) scopePos*=model::partTransform(gun.bones[i]);
    glm::mat4 const placement=glm::translate(glm::mat4(1.f),{0,1.5f,0})
        *glm::rotate(glm::mat4(1.f),glm::radians(180.f),{0,0,1})
        *glm::translate(glm::mat4(1.f),{0,1.5f,0})
        *aimInverse(gun,att.model,std::nullopt,attDisplay->views)
        *glm::translate(glm::mat4(1.f),{0,-1.5f,0});
    glm::mat4 const attBase=placement*scopePos*glm::translate(glm::mat4(1.f),{0,-1.5f,0});

    glm::mat4 viewMat(1.f);
    for (int i:att.model.path(viewBone)) viewMat*=model::partTransform(att.model.bones[i]);
    glm::vec4 const viewOrigin=attBase*viewMat*glm::vec4(0,0,0,1);
    CHECK(viewOrigin.x==doctest::Approx(0.f).epsilon(1e-4f));
    CHECK(viewOrigin.y==doctest::Approx(0.f).epsilon(1e-4f));
    CHECK(viewOrigin.z==doctest::Approx(0.f).epsilon(1e-4f));

    // Also verify views=[2] prefers scope_view_2 when present.
    auto multi=pack::parseJsonText(R"({"format_version":"1.12.0","minecraft:geometry":[{"description":{"texture_width":16,"texture_height":16},"bones":[{"name":"scope_view","pivot":[0,1,0]},{"name":"scope_view_2","pivot":[0,2,0]}]}]})");
    auto multiGeo=model::parseGeoModel(multi);
    CHECK(scopeViewBone(multiGeo,std::vector<int>{2})==multiGeo.find("scope_view_2"));
}

TEST_CASE("Scope clipInside keeps area inside convex mask and preserves attributes") {
    for (auto mask : Window{square(-.5, .5), square(0, 2), square(-2, 2), square(2, 3)}) {
        auto c = clipInside(quad(), glm::mat4(1), {mask});
        double const expectedArea = area(intersect(square(-1, 1), mask));
        CHECK(meshArea(c.clipped) == doctest::Approx(expectedArea));
        CHECK(c.untouched.empty());
        for (auto const& p : c.clipped) {
            CHECK(p.uv.x == doctest::Approx((p.pos.x + 1) * .5));
            CHECK(p.uv.y == doctest::Approx((p.pos.y + 1) * .5));
            CHECK(p.normal == glm::vec3(0, 0, 1));
        }
    }
    CHECK(clipInside(quad(), glm::mat4(1), {}).clipped.empty());
    // Overlapping identical masks must emit interior once, not twice.
    auto dup = clipInside(quad(), glm::mat4(1), {square(-.5, .5), square(-.5, .5)});
    CHECK(meshArea(dup.clipped) == doctest::Approx(1.0));
}

TEST_CASE("Multi-ocular combo scopes, reflex sights, and multi-zoom view tables match Java TACZ") {
    auto root = std::filesystem::path(TACZ_PROJECT_DIR) / "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(root));
    pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    // Combo scope: scope_amg_10 (ocular_sight + ocular_scope_2, division + division_2, 3 zoom steps)
    auto amg = pack::loadAttachmentAssets(packs, {"tacz", "scope_amg_10"});
    auto oculars = collectOculars(amg.model);
    REQUIRE(oculars.size() == 2);
    CHECK(amg.model.bones[oculars[0].bone].name == "ocular_sight");
    CHECK_FALSE(oculars[0].isScopeOcular);
    CHECK(amg.model.bones[oculars[1].bone].name == "ocular_scope_2");
    CHECK(oculars[1].isScopeOcular);
    CHECK(divisionSlot(amg.model, amg.model.find("division")) == 0);
    CHECK(divisionSlot(amg.model, amg.model.find("division_2")) == 1);

    auto const* amgEntry = packs.attachment({"tacz", "scope_amg_10"});
    REQUIRE(amgEntry);
    auto const* amgDisp = packs.attachmentDisplay(*amgEntry->index.display);
    REQUIRE(amgDisp);
    CHECK(gun::scopeView(amgDisp, 1.2f, 70.f, 0).zoom == doctest::Approx(7.25f));
    CHECK(gun::scopeView(amgDisp, 1.2f, 70.f, 1).zoom == doctest::Approx(4.25f));
    CHECK(gun::scopeView(amgDisp, 1.2f, 70.f, 2).zoom == doctest::Approx(1.25f));
    CHECK(gun::scopeView(amgDisp, 1.2f, 70.f, 3).zoom == doctest::Approx(7.25f)); // wrap-around
    CHECK(scopeViewBone(amg.model, amgDisp->views, 2) == amg.model.find("scope_view_2"));
    CHECK(scopeViewBone(amg.model, amgDisp->views, 0) == amg.model.find("scope_view"));

    // Reflex sight: sight_552 (sight=true, scope=false, single ocular + division)
    auto eotech = pack::loadAttachmentAssets(packs, {"tacz", "sight_552"});
    auto eotechOculars = collectOculars(eotech.model);
    REQUIRE(eotechOculars.size() == 1);
    CHECK_FALSE(eotechOculars[0].isScopeOcular);
    CHECK(part(eotech.model, eotech.model.find("division")) == Part::Division);
    CHECK(part(eotech.model, eotech.model.find("division_illuminated")) == Part::Division);
    CHECK(isIlluminatedBone(eotech.model, eotech.model.find("division_illuminated")));
}

TEST_CASE("TextShow config parsing, PAPI expansion, rangefinder drop, and sound volume A/B") {
    auto root = std::filesystem::path(TACZ_PROJECT_DIR) / "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(root));
    pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    auto const* xmEntry = packs.attachment({"tacz", "scope_xm157"});
    REQUIRE(xmEntry);
    auto const* xmDisp = packs.attachmentDisplay(*xmEntry->index.display);
    REQUIRE(xmDisp);
    auto it = xmDisp->textShows.find("rangefinder_text_show_pos");
    REQUIRE(it != xmDisp->textShows.end());
    CHECK(it->second.textKey == "%rangefinder% M");
    CHECK(it->second.align == pack::TextAlign::Right);
    CHECK(it->second.color == 0xFFFF00u);
    REQUIRE(it->second.rangefinder.has_value());
    CHECK(it->second.rangefinder->maxDistance == doctest::Approx(512.f));
    CHECK(it->second.rangefinder->showImpactPrediction);
    CHECK(it->second.rangefinder->impactPredictionColor == 0xFFFFFF00u);

    CHECK(model::textshow::formatRangefinderDistance(42.4, 512.0f) == "042");
    CHECK(model::textshow::formatRangefinderDistance(42.6, 512.0f) == "043");
    CHECK(model::textshow::resolveTextShowString(packs, "%ammo_count% / %rangefinder%", "en_us", {30, "Steve", "042"}) == "30 / 042");

    double const drop = model::textshow::calculateBallisticDrop(100.0, 0.0, 10.0f, 0.05f, 0.01f);
    CHECK(drop < 0.0);
    auto proj = model::textshow::computeImpactProjectionY(100.0, drop, 70.0f);
    REQUIRE(proj.has_value());
    CHECK(*proj > 0.0f);

    CHECK(model::textshow::buildFontAtlasRgba().size()
        == static_cast<size_t>(model::textshow::FontAtlasWidth) * model::textshow::FontAtlasHeight * 4);
    CHECK(model::textshow::FontAtlasWidth == 256);
    CHECK(model::textshow::FontAtlasHeight == 96);
    CHECK(model::textshow::measureTextWidth("042 M") < 22.0f);
    CHECK(model::textshow::measureTextWidth("§e042 M") == doctest::Approx(model::textshow::measureTextWidth("042 M")));
    auto verts = model::textshow::buildTextShowVertices("42 M", it->second);
    CHECK(verts.size() == 3 * 4); // '4','2','M' (space skipped) -> 3 quads
    for (auto const& gv : verts) CHECK(gv.vertex.normal == glm::vec3{0.0f, 1.0f, 0.0f});
    auto predQuads = model::textshow::buildImpactPredictionQuads(10.0f, 1.0f);
    CHECK(predQuads.size() == 16);
    for (auto const& v : predQuads) CHECK(v.normal == glm::vec3{0.0f, 1.0f, 0.0f});

    CHECK(gun::shootSoundVolume(false) == doctest::Approx(0.64f));
    CHECK(gun::shootSoundVolume(true) == doctest::Approx(0.36f));
}

TEST_CASE("3D scope visibility hides division and ocular bones outside first-person ADS while ScopeViewSwitcher tracks Java dynamics") {
    auto root = std::filesystem::path(TACZ_PROJECT_DIR) / "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(root));
    pack::GunPackRegistry packs;
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    auto lpvo = pack::loadAttachmentAssets(packs, {"tacz", "scope_lpvo_1_6"});
    auto baked = model::bake(lpvo.model, model::attachmentVisibility);
    // attachmentVisibility must never bake division/ocular black ring quads into 3P/dropped/attached base meshes.
    auto full = model::bake(lpvo.model, acogVisibility);
    CHECK(baked.size() < full.size());

    auto makeBone = [](std::string name) {
        model::Bone b;
        b.name = std::move(name);
        return b;
    };
    CHECK(model::attachmentVisibility(makeBone("scope_body"), nullptr) == model::Visit::Draw);
    CHECK(model::attachmentVisibility(makeBone("ocular_ring"), nullptr) == model::Visit::Draw);
    CHECK(model::attachmentVisibility(makeBone("ocular"), nullptr) == model::Visit::Hide);
    CHECK(model::attachmentVisibility(makeBone("ocular_scope"), nullptr) == model::Visit::Hide);
    CHECK(model::attachmentVisibility(makeBone("ocular_sight_2"), nullptr) == model::Visit::Hide);
    CHECK(model::attachmentVisibility(makeBone("division"), nullptr) == model::Visit::Hide);
    CHECK(model::attachmentVisibility(makeBone("division_2"), nullptr) == model::Visit::Hide);

    model::ScopeViewSwitcher switcher;
    glm::mat4 const m0 = glm::translate(glm::mat4{1}, glm::vec3{0.f, 0.f, 0.f});
    glm::mat4 const m1 = glm::translate(glm::mat4{1}, glm::vec3{1.f, 2.f, 0.f});
    CHECK(switcher.activeViewIndex(0) == 0);
    glm::mat4 init = switcher.update(0, m0, 0.016);
    CHECK(init[3].x == doctest::Approx(0.f));
    CHECK(init[3].y == doctest::Approx(0.f));

    // Switch target to view 1; first tick still passes old evaluated matrix (activeViewIndex == 0), then smoothly converges.
    CHECK(switcher.activeViewIndex(1) == 0);
    switcher.update(1, m0, 0.016);
    CHECK(switcher.activeViewIndex(1) == 1);
    glm::mat4 mid = switcher.update(1, m1, 0.15);
    CHECK(mid[3].x > 0.0f);
    CHECK(mid[3].x < 1.0f);
    glm::mat4 settled = mid;
    for (int i = 0; i < 60; ++i) settled = switcher.update(1, m1, 0.05);
    CHECK(settled[3].x == doctest::Approx(1.f).epsilon(0.01));
    CHECK(settled[3].y == doctest::Approx(2.f).epsilon(0.01));

    switcher.reset();
    CHECK(switcher.activeViewIndex(0) == 0);

    auto pts = gun::melee::debugRangePoints({0.0, 1.62, 0.0}, 0.0f, 0.0f, 3.0f, 90.0f);
    CHECK_FALSE(pts.empty());
    // When distance (2.25) > round(distance) (2), Java GunMeleeDebug omits points along the axis via unclamped acos(NaN).
    auto awpPts = gun::melee::debugRangePoints({0.0, 1.62, 0.0}, 0.0f, 0.0f, 2.25f, 30.0f);
    CHECK(awpPts.size() < 5);
    CHECK(gun::melee::debugRangePoints({0.0, 1.62, 0.0}, 0.0f, 0.0f, 0.0f, 90.0f).empty());
}
