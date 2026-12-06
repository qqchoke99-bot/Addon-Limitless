#include <ostream>
#include <vector>
#include <doctest/doctest.h>
#include "model/MuzzleMaterialDiagnostics.h"

using namespace tacz::model::muzzle;

TEST_CASE("Muzzle debug layer parser accepts only the documented values") {
    CHECK(parseDiagnosticLayer("both")==DiagnosticLayer::Both);
    CHECK(parseDiagnosticLayer("background")==DiagnosticLayer::Background);
    CHECK(parseDiagnosticLayer("energy")==DiagnosticLayer::Energy);
    for (auto value:{"","Both","BACKGROUND","glow","all","none","energy "," background"})
        CHECK_FALSE(parseDiagnosticLayer(value));
    for (auto layer:{DiagnosticLayer::Both,DiagnosticLayer::Background,DiagnosticLayer::Energy})
        CHECK(parseDiagnosticLayer(diagnosticLayerName(layer))==layer);
}

TEST_CASE("Muzzle debug layer defaults to both and only gates the selected draw") {
    LayerDiagnostic diagnostic;
    CHECK(diagnostic.layer==DiagnosticLayer::Both);
    CHECK(diagnostic.draws(false));
    CHECK(diagnostic.draws(true));
    for (auto value:{"background","energy","both"}) {
        auto parsed=parseDiagnosticLayer(value);
        REQUIRE(parsed);
        diagnostic.layer=*parsed;
        CHECK(diagnostic.draws(false)==(value!=std::string_view("energy")));
        CHECK(diagnostic.draws(true)==(value!=std::string_view("background")));
    }
}

TEST_CASE("Muzzle debug layer resets on world exit even without render resources") {
    LayerDiagnostic diagnostic;
    CHECK_FALSE(diagnostic.reset());
    for (auto layer:{DiagnosticLayer::Background,DiagnosticLayer::Energy}) {
        diagnostic.layer=layer;
        CHECK(diagnostic.reset());
        CHECK(diagnostic.layer==DiagnosticLayer::Both);
        CHECK(diagnostic.draws(false));
        CHECK(diagnostic.draws(true));
        CHECK_FALSE(diagnostic.reset());
    }
}

TEST_CASE("Muzzle fixed RTX cutout preserves normal and deferred entity UV constants") {
    CHECK(RtxCutoutMaterialIndex==6);
    for (int lighting:{-1,0,1,2}) {
        CHECK(usesRtxCutout(lighting)==(lighting==1));
        CHECK(drawUvAnimation(lighting,false)==std::array<float,4>{0,0,1,1});
        CHECK(drawUvAnimation(lighting,true)==(lighting==1 ? std::array<float,4>{0,0,1,1} : std::array<float,4>{1,1,1,1}));
    }
}

TEST_CASE("Muzzle material resolution distinguishes absent info from absent native material") {
    CHECK(materialResolution(false,false)==MaterialResolution::MissingInfo);
    CHECK(materialResolution(false,true)==MaterialResolution::MissingInfo);
    CHECK(materialResolution(true,false)==MaterialResolution::MissingNative);
    CHECK(materialResolution(true,true)==MaterialResolution::Resolved);
    CHECK(resolutionName(MaterialResolution::MissingInfo)=="missing-info");
    CHECK(resolutionName(MaterialResolution::MissingNative)=="missing-native");
    CHECK(resolutionName(MaterialResolution::Resolved)=="resolved");
}

TEST_CASE("Muzzle resolution diagnostic is once per world, not per gun or backend reload") {
    ResolutionDiagnostic diagnostic;
    CHECK_FALSE(diagnostic.take(0));
    CHECK(diagnostic.take(3));
    for (int reload=0;reload<10;++reload) CHECK_FALSE(diagnostic.take(3));
    CHECK_FALSE(diagnostic.take(0));
    CHECK_FALSE(diagnostic.take(3));
    CHECK(diagnostic.take(4));
    CHECK_FALSE(diagnostic.take(4));
}

TEST_CASE("Muzzle diagnostic names identify the approved native entity layers") {
    CHECK(std::string_view(BackgroundMaterial)=="entity_alphablend");
    CHECK(std::string_view(EnergyMaterial)=="charged_creeper");
    CHECK(std::string_view(materialName(false))=="entity_alphablend");
    CHECK(std::string_view(materialName(true))=="charged_creeper");
}

TEST_CASE("Muzzle entity materials select switchable group rather than unresolved common placeholders") {
    struct Groups {
        static int& common() { static int value=1; return value; }
        static int& switchable() { static int value=2; return value; }
    };
    CHECK(&materialGroup<Groups>()==&Groups::switchable());
    CHECK(&materialGroup<Groups>()!=&Groups::common());
    CHECK(std::string_view(MaterialGroupName)=="switchable");
}

TEST_CASE("Muzzle energy UV animation is Java's fixed whole-tile offset, never a time scroll") {
    auto background=uvAnimation(false),energy=uvAnimation(true);
    CHECK(background==std::array<float,4>{0,0,1,1});
    CHECK(energy==std::array<float,4>{1,1,1,1});
    // Both scales stay one: full texture, not UV collapse or a second size ramp.
    for (float u:{0.f,.25f,.75f}) {
        CHECK(u*energy[2]+energy[0]==u+1.f);
        CHECK(u*background[2]+background[0]==u);
    }
}

TEST_CASE("Muzzle energy texture premultiplies RGB and zeroes Java alpha-cutout background texels") {
    std::vector<uint8_t> rgba{
        71, 112, 76, 0,      // transparent background RGB -> cleared to 0
        245, 247, 247, 2,    // near-zero alpha artifact (< 26) -> cleared to 0
        181, 80, 51, 25,     // just below 0.1 cutoff (< 26) -> cleared to 0
        200, 100, 50, 128,   // translucent flame -> premultiplied RGB
        255, 255, 255, 255,  // opaque flame core -> preserved
        99, 88               // trailing incomplete pixel -> untouched
    };
    premultiplyEnergyRgba(rgba);
    CHECK(rgba[0]==0); CHECK(rgba[1]==0); CHECK(rgba[2]==0); CHECK(rgba[3]==0);
    CHECK(rgba[4]==0); CHECK(rgba[5]==0); CHECK(rgba[6]==0); CHECK(rgba[7]==0);
    CHECK(rgba[8]==0); CHECK(rgba[9]==0); CHECK(rgba[10]==0); CHECK(rgba[11]==0);
    CHECK(rgba[12]==100); CHECK(rgba[13]==50); CHECK(rgba[14]==25); CHECK(rgba[15]==128);
    CHECK(rgba[16]==255); CHECK(rgba[17]==255); CHECK(rgba[18]==255); CHECK(rgba[19]==255);
    CHECK(rgba[20]==99); CHECK(rgba[21]==88);
}
