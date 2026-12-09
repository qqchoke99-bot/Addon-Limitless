#include <doctest/doctest.h>
#include <zlib.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "model/GeoModel.h"
#include "model/HitboxDebug.h"
#include "model/HitSurfaceParticles.h"
#include "model/JavaBlockModel.h"
#include "model/PackedUV.h"
#include "model/TaczBlocks.h"
#include "pack/BuiltinAssets.h"
#include "pack/CreativeCatalog.h"
#include "pack/GunPackParser.h"

namespace {
using namespace tacz;
namespace mb = model::blocks;
namespace jb = model::javablock;
namespace hp = model::hitparticle;
} // namespace

TEST_CASE("Target front face detection matches horizontal cardinal facing") {
    CHECK(mb::targetFrontHitFace("north") == 2);
    CHECK(mb::targetFrontHitFace("south") == 3);
    CHECK(mb::targetFrontHitFace("west") == 4);
    CHECK(mb::targetFrontHitFace("east") == 5);

    CHECK(mb::isTargetFrontFace("north", 2));
    CHECK_FALSE(mb::isTargetFrontFace("north", 3));
    CHECK(mb::isTargetFrontFace("south", 3));
    CHECK_FALSE(mb::isTargetFrontFace("south", 2));
    CHECK(mb::isTargetFrontFace("west", 4));
    CHECK(mb::isTargetFrontFace("east", 5));
    CHECK_FALSE(mb::isTargetFrontFace("east", 0));
    CHECK_FALSE(mb::isTargetFrontFace("east", 1));
}

TEST_CASE("Target redstone strength matches Java TargetBlock.getRedstoneStrength") {
    CHECK(mb::targetRedstoneStrength({10.5, 64.9, -3.5}, 2, false) == 1);
    CHECK(mb::targetRedstoneStrength({10.5, 64.32, 3.0}, 2, true) == 15);
    CHECK(mb::targetRedstoneStrength({-10.5, 64.32, -3.0}, 3, true) == 15);
    CHECK(mb::targetRedstoneStrength({-10.38, 64.32, -3.0}, 2, true) == 8);
    CHECK(mb::targetRedstoneStrength({10.75, 64.32, 3.0}, 2, true) == 1);
    CHECK(mb::targetRedstoneStrength({10.9, 64.9, 3.0}, 4, true) == 1);
}

TEST_CASE("Target hinge rotation interpolates Java 45/18 deg per tick") {
    float r = 0.0f;
    r       = mb::targetStepRotation(r, false);
    CHECK(r == doctest::Approx(45.0f));
    r = mb::targetStepRotation(r, false);
    CHECK(r == doctest::Approx(90.0f));
    r = mb::targetStepRotation(r, false);
    CHECK(r == doctest::Approx(90.0f));

    for (int i = 0; i < 4; ++i) r = mb::targetStepRotation(r, true);
    CHECK(r == doctest::Approx(18.0f));
    r = mb::targetStepRotation(r, true);
    CHECK(r == doctest::Approx(0.0f));
    r = mb::targetStepRotation(r, true);
    CHECK(r == doctest::Approx(0.0f));
}

TEST_CASE("Statue matrices and END_ROD particle origin match facing") {
    auto const n = mb::statueParticleOrigin(10, 64, 20, "north");
    CHECK(n.x == doctest::Approx(10.5));
    CHECK(n.y == doctest::Approx(66.25));
    CHECK(n.z == doctest::Approx(19.75));

    auto const s = mb::statueParticleOrigin(10, 64, 20, "south");
    CHECK(s.z == doctest::Approx(21.25));

    auto const e = mb::statueParticleOrigin(10, 64, 20, "east");
    CHECK(e.x == doctest::Approx(11.25));
    CHECK(e.z == doctest::Approx(20.5));

    auto const m0 = mb::statueGunMatrix("north", 0);
    auto const m1 = mb::statueGunMatrix("south", 1500);
    CHECK(std::isfinite(m0[3][0]));
    CHECK(std::isfinite(m1[3][1]));
}

TEST_CASE("StatueGunVisual and TargetName encode/decode round-trip") {
    CHECK(mb::encodeTargetName("").empty());
    CHECK_FALSE(mb::decodeTargetName("other:foo").has_value());
    CHECK(mb::decodeTargetName(mb::encodeTargetName("Range Target #1")) == std::string("Range Target #1"));

    mb::StatueGunVisual v;
    v.gunId                 = "tacz:ak47";
    v.displayId             = "tacz:ak47_default";
    v.attachments["scope"]  = "tacz:scope_acog_ta31";
    v.attachments["muzzle"] = "tacz:muzzle_silence_ptilopsis";
    v.attachmentLaserColors["laser"] = 0x00FF88;
    v.gunLaserColor         = 0xFF3300;

    auto const encoded = mb::encodeStatueGunVisual(v);
    REQUIRE(encoded.starts_with(mb::StatueGunVisualPrefix));
    auto const decoded = mb::decodeStatueGunVisual(encoded);
    REQUIRE(decoded.has_value());
    CHECK(*decoded == v);
    CHECK_FALSE(mb::decodeStatueGunVisual("tacz_wb:tacz:gun_smith_table").has_value());
}

TEST_CASE("Custom hit cloud effect resolves gunpack tint and sound throttle deduplicates per tick") {
    CHECK(hp::usesCustomCloudEffect(hp::StandardId::Explode));
    CHECK(hp::usesCustomCloudEffect(hp::StandardId::Smoke));
    CHECK(hp::usesCustomCloudEffect(hp::StandardId::LargeSmoke));
    CHECK(hp::usesCustomCloudEffect(hp::StandardId::WhiteSmoke));
    CHECK(hp::usesCustomCloudEffect(hp::StandardId::DustPlume));
    CHECK_FALSE(hp::usesCustomCloudEffect(hp::StandardId::Flame));

    auto const hex = hp::parseColorHex("#8A8175");
    REQUIRE(hex.has_value());
    auto const tinted = hp::resolveCloudColor(hp::StandardId::Explode, hex, 0.5f);
    CHECK(tinted.r == doctest::Approx(hex->r));
    CHECK(tinted.g == doctest::Approx(hex->g));
    CHECK(tinted.b == doctest::Approx(hex->b));

    auto const untintedSmoke = hp::resolveCloudColor(hp::StandardId::Smoke, std::nullopt, 0.0f);
    CHECK(untintedSmoke.r == doctest::Approx(0.15f));
    auto const untintedCloud = hp::resolveCloudColor(hp::StandardId::Explode, std::nullopt, 1.0f);
    CHECK(untintedCloud.r == doctest::Approx(0.90f));

    CHECK(hp::resolveCloudSize(hp::StandardId::Smoke, std::nullopt, 0.0f) == doctest::Approx(0.10f));
    CHECK(hp::resolveCloudSize(hp::StandardId::Smoke, std::nullopt, 1.0f) == doctest::Approx(0.20f));
    CHECK(hp::resolveCloudSize(hp::StandardId::Explode, std::nullopt, 0.0f) == doctest::Approx(0.25f));
    CHECK(hp::resolveCloudSize(hp::StandardId::Explode, 1.0f, 0.5f) == doctest::Approx(0.375f));
    CHECK(hp::resolveCloudSize(hp::StandardId::LargeSmoke, std::nullopt, 1.0f) == doctest::Approx(0.50f));
    CHECK(hp::resolveCloudSize(hp::StandardId::WhiteSmoke, 0.8f, 0.5f) == doctest::Approx(0.30f));
    CHECK(hp::resolveCloudSize(hp::StandardId::DustPlume, 0.6f, 0.0f) == doctest::Approx(0.15f));
    CHECK(hp::resolveCloudAccelY(hp::StandardId::Smoke) == doctest::Approx(0.08f));
    CHECK(hp::resolveCloudAccelY(hp::StandardId::Explode) == doctest::Approx(0.0f));

    hp::HitSoundThrottle throttle;
    CHECK(throttle.tryAcquire(100, "stone"));
    CHECK_FALSE(throttle.tryAcquire(100, "stone"));
    CHECK(throttle.tryAcquire(100, "wood"));
    CHECK(throttle.tryAcquire(101, "stone"));
}

#ifdef TACZ_PROJECT_DIR
TEST_CASE("Built-in target and statue GeoModels and textures are embedded and valid") {
    auto targetModelBytes = pack::builtinAsset("assets/tacz/models/bedrock/target.json");
    auto statueModelBytes = pack::builtinAsset("assets/tacz/models/bedrock/statue.json");
    REQUIRE(targetModelBytes);
    REQUIRE(statueModelBytes);

    auto targetGeo = model::parseGeoModel(pack::parseJsonText(*targetModelBytes));
    auto statueGeo = model::parseGeoModel(pack::parseJsonText(*statueModelBytes));
    CHECK(targetGeo.find("target_upper") >= 0);
    CHECK_FALSE(targetGeo.bones.empty());
    CHECK(statueGeo.find("statue") >= 0);
    CHECK_FALSE(statueGeo.bones.empty());

    // Unnamed rotated-cube helper bones (e.g. center_illuminated bullseye) must inherit illuminated
    // and resolve ancestry by walking bone.parent rather than geo.find(bone.name).
    auto isUnderTargetUpper = [&](model::Bone const& bone) {
        int const upperIdx = targetGeo.find("target_upper");
        if (upperIdx < 0) return false;
        if (bone.name == "target_upper") return true;
        int cur = bone.parent;
        for (size_t step = 0; cur >= 0 && step < targetGeo.bones.size(); ++step) {
            if (cur == upperIdx) return true;
            cur = targetGeo.bones[static_cast<size_t>(cur)].parent;
        }
        return false;
    };
    int const centerIdx = targetGeo.find("center_illuminated");
    REQUIRE(centerIdx >= 0);
    CHECK(targetGeo.bones[static_cast<size_t>(centerIdx)].illuminated);
    auto const upperUnlit = model::bake(targetGeo, [&](model::Bone const& b, model::Bone const*) {
        if (b.name == "head") return model::Visit::Hide;
        if (!isUnderTargetUpper(b)) return model::Visit::Hide;
        return b.illuminated ? model::Visit::Hide : model::Visit::Draw;
    });
    auto litGeo = targetGeo;
    for (auto& bone : litGeo.bones) {
        if (!bone.illuminated) bone.quads.clear();
    }
    auto const upperLit = model::bake(litGeo, [&](model::Bone const& b, model::Bone const*) {
        if (b.name == "head") return model::Visit::Hide;
        return isUnderTargetUpper(b) ? model::Visit::Draw : model::Visit::Hide;
    });
    CHECK(upperUnlit.size() > 96);
    CHECK(upperLit.size() == 4);

    pack::GunPackRegistry emptyPacks;
    auto const            catalog = pack::buildCreativeCatalog(emptyPacks);
    CHECK(catalog.groups.empty());

    auto const deco = pack::builtinDecorationCreativeItems();
    REQUIRE(deco.size() == 9);
    CHECK(deco[0].itemName == "tacz:target");
    CHECK(deco[1].itemName == "tacz:statue");
    CHECK(deco[2].itemName == "tacz:gun_pegboard");
    CHECK(deco[3].itemName == "tacz:glow_gun_pegboard");
    CHECK(deco[4].itemName == "tacz:ammo_storage");
    CHECK(deco[5].itemName == "tacz:ammo_storage_gold");
    CHECK(deco[6].itemName == "tacz:ammo_storage_diamond");
    CHECK(deco[7].itemName == "tacz:gun_display_case");
    CHECK(deco[8].itemName == "tacz:target_minecart");
    for (auto const& item : deco) {
        CHECK(item.userData.empty());
    }

    auto const ammoBoxes = pack::builtinAmmoBoxCreativeItems();
    REQUIRE(ammoBoxes.size() == 5);
    for (auto const& box : ammoBoxes) {
        CHECK(box.itemName == "tacz:ammo_box");
        CHECK(box.isBlock);
        CHECK_FALSE(box.userData.empty());
    }
}

TEST_CASE("All 39 Java block model JSONs parse cleanly and bake expected batches") {
    auto const root   = std::filesystem::path(TACZ_PROJECT_DIR);
    auto const dir    = root / "resources/tacz/models/block";
    size_t     parsed = 0;

    for (auto const& entry : std::filesystem::directory_iterator(dir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") continue;
        std::ifstream file(entry.path(), std::ios::binary);
        std::string   bytes{std::istreambuf_iterator<char>(file), {}};
        REQUIRE_FALSE(bytes.empty());

        auto const rel      = "assets/tacz/models/block/" + entry.path().filename().string();
        auto const embedded = pack::builtinAsset(rel);
        REQUIRE(embedded.has_value());
        CHECK(nlohmann::json::parse(*embedded) == nlohmann::json::parse(bytes));

        auto model = jb::parseJavaBlockModelText(*embedded, [](std::string_view p) { return pack::builtinAsset(p); });
        REQUIRE(model.has_value());
        auto const batches = jb::bakeJavaBlockModel(*model, 90);
        if (entry.path().filename() == "display_case_core.json") {
            CHECK(batches.empty());
        } else {
            CHECK_FALSE(batches.empty());
            for (auto const& b : batches) {
                CHECK_FALSE(b.textureId.empty());
                CHECK(b.vertices.size() % 4 == 0);
                CHECK_FALSE(b.vertices.empty());
            }
        }
        ++parsed;
    }
    CHECK(parsed == 39);

    auto const glowBytes = pack::builtinAsset("assets/tacz/models/block/glow_gun_pegboard_corner_dyed.json");
    REQUIRE(glowBytes.has_value());
    auto const glowModel = jb::parseJavaBlockModelText(*glowBytes);
    REQUIRE(glowModel.has_value());
    auto const glowBatches = jb::bakeJavaBlockModel(*glowModel, 0);
    bool       hasTinted   = false;
    bool       hasLight    = false;
    for (auto const& b : glowBatches) {
        if (b.tinted && !b.fullbright) hasTinted = true;
        if (!b.tinted && b.fullbright) hasLight = true;
    }
    CHECK(hasTinted);
    CHECK(hasLight);
}

TEST_CASE("DisplayCase multipart model parts match gun_display_case.json") {
    auto const isolatedLocked = jb::displayCaseModelParts(false, false, false, false, true);
    CHECK(isolatedLocked.size() == 7);
    CHECK(isolatedLocked[0] == "tacz:block/display_case_core");
    CHECK(isolatedLocked[1] == "tacz:block/display_case_back_panel");
    CHECK(isolatedLocked.back() == "tacz:block/display_case_glass_single");

    auto const centerOpen = jb::displayCaseModelParts(true, true, true, true, false);
    REQUIRE(centerOpen.size() == 2);
    CHECK(centerOpen[0] == "tacz:block/display_case_core");
    CHECK(centerOpen[1] == "tacz:block/display_case_back_panel");

    auto const centerLocked = jb::displayCaseModelParts(true, true, true, true, true);
    REQUIRE(centerLocked.size() == 3);
    CHECK(centerLocked[2] == "tacz:block/display_case_glass_center");

    auto const lrOpen = jb::displayCaseModelParts(true, true, false, false, false);
    CHECK(lrOpen == std::vector<std::string>{
        "tacz:block/display_case_core",
        "tacz:block/display_case_back_panel",
        "tacz:block/display_case_edge_up",
        "tacz:block/display_case_edge_down",
    });

    auto const ruLocked = jb::displayCaseModelParts(false, true, false, true, true);
    CHECK(ruLocked.back() == "tacz:block/display_case_glass_corner_right_up");
}
#endif

TEST_CASE("TaczBlocks predicates, rayClipBoxes on Target T-shape, and outer wireframes") {
    CHECK(mb::isAnyTaczBlockName("tacz:gun_smith_table"));
    CHECK(mb::isAnyTaczBlockName(mb::TargetBlockName));
    CHECK(mb::isAnyTaczBlockName(mb::GunPegboardBlockName));
    CHECK(mb::isAnyTaczBlockName(mb::GlowGunPegboardBlockName));
    CHECK(mb::isAnyTaczBlockName(mb::GunDisplayCaseBlockName));
    CHECK(mb::isAnyTaczBlockName(mb::AmmoStorageBlockName));
    CHECK(mb::isAnyTaczBlockName(mb::AmmoStorageGoldBlockName));
    CHECK(mb::isAnyTaczBlockName(mb::AmmoStorageDiamondBlockName));
    CHECK_FALSE(mb::isTaczDecorationBlockName(mb::GunPegboardBlockName));
    CHECK(mb::ammoStorageCapacityStacks(mb::AmmoStorageBlockName) == 216);
    CHECK(mb::ammoStorageCapacityStacks(mb::AmmoStorageGoldBlockName) == 432);
    CHECK(mb::ammoStorageCapacityStacks(mb::AmmoStorageDiamondBlockName) == 864);

    // Target lower T-shape facing north: post [6..10, 0..16, 6..10] + crossbar [2..14, 13..16, 6..10].
    auto const boxes = mb::targetShapeBoxes("north", 0, true);
    REQUIRE(boxes.size() == 2);

    // Hit center post from north (-Z toward +Z)
    auto const hitPost = mb::rayClipBoxes(boxes, {0.5, 0.25, -0.5}, {0.5, 0.25, 1.5});
    CHECK(hitPost.hit);
    CHECK(hitPost.face == 2);
    CHECK(hitPost.localPos.z == doctest::Approx(6.0 / 16.0));

    // Hit crossbar wing (x = 3/16, y = 14.5/16) from north
    auto const hitWing = mb::rayClipBoxes(boxes, {3.0 / 16.0, 14.5 / 16.0, -0.5}, {3.0 / 16.0, 14.5 / 16.0, 1.5});
    CHECK(hitWing.hit);
    CHECK(hitWing.face == 2);

    // Miss empty lower corner under crossbar (x = 3/16, y = 8/16)
    auto const missCorner = mb::rayClipBoxes(boxes, {3.0 / 16.0, 8.0 / 16.0, -0.5}, {3.0 / 16.0, 8.0 / 16.0, 1.5});
    CHECK_FALSE(missCorner.hit);

    // Target lower T wireframe: exactly 24 segments, no interior seam across y=13/16 between x=6/16..10/16.
    auto const tWire = mb::targetLowerTWireframe("north");
    CHECK(tWire.size() == 24);
    for (auto const& seg : tWire) {
        bool const isInteriorSeam =
            std::abs(seg.a.y - 13.0f / 16.0f) < 1e-5f && std::abs(seg.b.y - 13.0f / 16.0f) < 1e-5f
            && std::min(seg.a.x, seg.b.x) >= 6.0f / 16.0f - 1e-5f
            && std::max(seg.a.x, seg.b.x) <= 10.0f / 16.0f + 1e-5f
            && std::abs(seg.a.x - seg.b.x) > 1e-4f;
        CHECK_FALSE(isInteriorSeam);
    }

    // Pegboard wireframes: 12 for straight, 18 for corner L-shape, 12 for slot highlight.
    CHECK(mb::pegboardCornerWireframe("north", mb::PegboardShape::Straight).size() == 12);
    CHECK(mb::pegboardCornerWireframe("north", mb::PegboardShape::CornerLeft).size() == 18);
    CHECK(mb::pegboardCornerWireframe("east", mb::PegboardShape::CornerRight).size() == 18);
    CHECK(mb::slotHighlightWireframe("west", 5).size() == 12);
}

TEST_CASE("Pegboard & DisplayCase slot mapping, corner active mask, dye mixing, and codec") {
    CHECK(mb::isPegboardSlotActive(mb::PegboardShape::Straight, 0));
    CHECK_FALSE(mb::isPegboardSlotActive(mb::PegboardShape::Straight, 16));
    // CornerLeft: blockedColumn on face0 (secondFace=false) is col 3; on face1 (secondFace=true) is col 0.
    CHECK(mb::isPegboardSlotActive(mb::PegboardShape::CornerLeft, 0));
    CHECK_FALSE(mb::isPegboardSlotActive(mb::PegboardShape::CornerLeft, 3));
    CHECK_FALSE(mb::isPegboardSlotActive(mb::PegboardShape::CornerLeft, 16));
    CHECK(mb::isPegboardSlotActive(mb::PegboardShape::CornerLeft, 19));

    // North pegboard front face is at z = 13/16.
    CHECK(mb::pegboardHitToSlot("north", mb::PegboardShape::Straight, {0.1, 0.1, 13.0 / 16.0}) == 0);
    CHECK(mb::pegboardHitToSlot("north", mb::PegboardShape::Straight, {0.9, 0.9, 13.0 / 16.0}) == 15);
    // CornerLeft blocks col 3 on north face -> x=0.9 is nullopt, x=0.1 is slot 0;
    // west corner face blocks col 0 (z=0.9 -> nullopt), while col 3 (z=0.1) is slot 19.
    CHECK(mb::pegboardHitToSlot("north", mb::PegboardShape::CornerLeft, {0.1, 0.1, 13.0 / 16.0}) == 0);
    CHECK_FALSE(mb::pegboardHitToSlot("north", mb::PegboardShape::CornerLeft, {0.9, 0.1, 13.0 / 16.0}).has_value());
    CHECK_FALSE(mb::pegboardHitToSlot("north", mb::PegboardShape::CornerLeft, {13.0 / 16.0, 0.1, 0.9}).has_value());
    CHECK(mb::pegboardHitToSlot("north", mb::PegboardShape::CornerLeft, {13.0 / 16.0, 0.1, 0.1}) == 19);

    CHECK(mb::displayCaseHitToSlot("south", {0.9, 0.1, 3.0 / 16.0}) == 0);
    CHECK(mb::displayCaseHitToSlot("south", {0.1, 0.9, 3.0 / 16.0}) == 15);

    auto const mat = mb::displaySlotWorldMatrix("north", mb::PegboardShape::Straight, 0, 2);
    CHECK(mat[3][0] == doctest::Approx(0.125f));
    CHECK(mat[3][1] == doctest::Approx(0.125f));
    CHECK(mat[3][2] == doctest::Approx(0.75f));

    CHECK(mb::canPlaceOnPegboard("tacz:modern_kinetic_gun", true, false, false));
    CHECK(mb::canPlaceOnPegboard("tacz:ammo_box", false, false, false));
    CHECK_FALSE(mb::canPlaceOnPegboard("minecraft:stone", false, false, false));

    auto const red = mb::dyeColorFromItemName("minecraft:red_dye");
    auto const blue = mb::dyeColorFromItemName("minecraft:blue_dye");
    REQUIRE(red.has_value());
    REQUIRE(blue.has_value());
    CHECK(*red == 0xB02E26);
    int const firstDye = mb::mixDyeColor(std::nullopt, *red);
    CHECK(firstDye == *red);
    int const mixed = mb::mixDyeColor(firstDye, *blue);
    CHECK(mixed != *red);
    CHECK(mixed != *blue);

    mb::PegboardData pData;
    pData.color          = mixed;
    pData.inheritedColor = true;
    pData.slotShape      = mb::PegboardShape::CornerRight;
    pData.slots[5]       = mb::StoredDisplaySlot{"tacz:modern_kinetic_gun", R"({"GunId":"tacz:ak47"})", 3};
    auto const sherds    = mb::packSherdSlots(mb::PegboardDataPrefix, mb::encodePegboardData(pData));
    auto const unpacked  = mb::unpackSherdSlots(sherds, mb::PegboardDataPrefix);
    REQUIRE(unpacked.has_value());
    auto const decodedPeg = mb::decodePegboardData(*unpacked);
    REQUIRE(decodedPeg.has_value());
    CHECK(*decodedPeg == pData);

    mb::DisplayCaseData cData;
    cData.slots[10]    = mb::StoredDisplaySlot{"tacz:ammo", R"({"AmmoId":"tacz:9mm"})", 7};
    auto const decCase = mb::decodeDisplayCaseData(mb::encodeDisplayCaseData(cData));
    REQUIRE(decCase.has_value());
    CHECK(*decCase == cData);
}

TEST_CASE("Bedrock selection/collision boxes align without X-mirror, computePegboardPlacementFacing & Lamium itemTooltip") {
    // East/West pegboard plates and display case boxes map min.x directly via origin.x = min.x * 16 - 8 (no X mirror).
    auto const westPeg = mb::box3ToBedrockBox(mb::pegboardShapeBoxes("west", mb::PegboardShape::Straight)[0]);
    CHECK(westPeg.origin == std::array<int, 3>{5, 0, -8});
    CHECK(westPeg.size == std::array<int, 3>{3, 16, 16});

    auto const eastPeg = mb::box3ToBedrockBox(mb::pegboardShapeBoxes("east", mb::PegboardShape::Straight)[0]);
    CHECK(eastPeg.origin == std::array<int, 3>{-8, 0, -8});
    CHECK(eastPeg.size == std::array<int, 3>{3, 16, 16});

    auto const northPeg = mb::box3ToBedrockBox(mb::pegboardShapeBoxes("north", mb::PegboardShape::Straight)[0]);
    CHECK(northPeg.origin == std::array<int, 3>{-8, 0, 5});
    CHECK(northPeg.size == std::array<int, 3>{16, 16, 3});

    auto const westCase = mb::box3ToBedrockBox(mb::displayCaseShapeBoxes("west", true, false)[0]);
    CHECK(westCase.origin == std::array<int, 3>{-4, 0, -8});
    CHECK(westCase.size == std::array<int, 3>{12, 16, 16});

    auto const eastCase = mb::box3ToBedrockBox(mb::displayCaseShapeBoxes("east", true, false)[0]);
    CHECK(eastCase.origin == std::array<int, 3>{-8, 0, -8});
    CHECK(eastCase.size == std::array<int, 3>{12, 16, 16});

    // Legacy minecraft:selection_box mirrors X via origin.x = 8 - max.x * 16.
    auto const westPegSel = mb::box3ToBedrockSelectionBox(mb::pegboardShapeBoxes("west", mb::PegboardShape::Straight)[0]);
    CHECK(westPegSel.origin == std::array<int, 3>{-8, 0, -8});
    CHECK(westPegSel.size == std::array<int, 3>{3, 16, 16});

    auto const eastPegSel = mb::box3ToBedrockSelectionBox(mb::pegboardShapeBoxes("east", mb::PegboardShape::Straight)[0]);
    CHECK(eastPegSel.origin == std::array<int, 3>{5, 0, -8});
    CHECK(eastPegSel.size == std::array<int, 3>{3, 16, 16});

    auto const northPegSel = mb::box3ToBedrockSelectionBox(mb::pegboardShapeBoxes("north", mb::PegboardShape::Straight)[0]);
    CHECK(northPegSel.origin == std::array<int, 3>{-8, 0, 5});
    CHECK(northPegSel.size == std::array<int, 3>{16, 16, 3});

    auto const westCaseSel = mb::box3ToBedrockSelectionBox(mb::displayCaseShapeBoxes("west", true, false)[0]);
    CHECK(westCaseSel.origin == std::array<int, 3>{-8, 0, -8});
    CHECK(westCaseSel.size == std::array<int, 3>{12, 16, 16});

    auto const eastCaseSel = mb::box3ToBedrockSelectionBox(mb::displayCaseShapeBoxes("east", true, false)[0]);
    CHECK(eastCaseSel.origin == std::array<int, 3>{-4, 0, -8});
    CHECK(eastCaseSel.size == std::array<int, 3>{12, 16, 16});

    // Extending a pegboard rightwards keeps static-lifetime facing (must outlive temporary clickedCardinal string).
    {
        std::string tmpClicked = "south";
        CHECK(mb::computePegboardPlacementFacing("south", "east", 5, true, tmpClicked, mb::PegboardShape::Straight) == "south");
        auto const res = mb::computePegboardPlacementFacing("north", "east", 5, true, tmpClicked, mb::PegboardShape::Straight);
        tmpClicked.assign("XXXXX");
        CHECK(res == "south");
    }
    CHECK(mb::computePegboardPlacementFacing("south", "north", 2, true, "east", mb::PegboardShape::CornerLeft) == "north");
    CHECK(mb::computePegboardPlacementFacing("south", "south", 3, true, "east", mb::PegboardShape::CornerRight) == "south");
    CHECK(mb::computePegboardPlacementFacing("west", "up", 1, false, "", mb::PegboardShape::Straight) == "west");
    CHECK(mb::computePegboardPlacementFacing("west", "north", 2, false, "", mb::PegboardShape::Straight) == "north");

    // All 16 standard Bedrock dye item names resolve.
    constexpr std::array<std::string_view, 16> kAllDyes{
        "minecraft:white_dye",
        "minecraft:orange_dye",
        "minecraft:magenta_dye",
        "minecraft:light_blue_dye",
        "minecraft:yellow_dye",
        "minecraft:lime_dye",
        "minecraft:pink_dye",
        "minecraft:gray_dye",
        "minecraft:light_gray_dye",
        "minecraft:cyan_dye",
        "minecraft:purple_dye",
        "minecraft:blue_dye",
        "minecraft:brown_dye",
        "minecraft:green_dye",
        "minecraft:red_dye",
        "minecraft:black_dye",
    };
    for (auto name : kAllDyes) {
        CHECK(mb::dyeColorFromItemName(name).has_value());
    }
    CHECK_FALSE(mb::dyeColorFromItemName("minecraft:stone").has_value());

    // Multi-dye DyeableLeatherItem.dyeArmor math.
    CHECK_FALSE(mb::mixDyeColors(std::nullopt, {}).has_value());
    CHECK(mb::mixDyeColors(0x123456, {}) == 0x123456);
    std::array<int, 1> const zeroDye{0x000000};
    CHECK(mb::mixDyeColors(0x000000, zeroDye) == 0);

    int const red    = *mb::dyeColorFromItemName("minecraft:red_dye");
    int const blue   = *mb::dyeColorFromItemName("minecraft:blue_dye");
    int const yellow = *mb::dyeColorFromItemName("minecraft:yellow_dye");
    std::array<int, 3> const tri{red, blue, yellow};
    auto const triMixed = mb::mixDyeColors(std::nullopt, tri);
    REQUIRE(triMixed.has_value());
    CHECK(*triMixed == 0xC8866D);
    CHECK(mb::mixDyeColors(red, std::array<int, 1>{blue}) == mb::mixDyeColor(red, blue));

    // Lamium inspection requires both itemDetails and itemTooltip (either false disables details).
    auto const inspOnly = model::hitboxdebug::parseLamiumSettingsJson(R"({"inspection":{"itemDetails":true}})");
    REQUIRE(inspOnly.has_value());
    CHECK(inspOnly->itemDetails);
    CHECK_FALSE(inspOnly->hitboxes);

    auto const tooltipOff = model::hitboxdebug::parseLamiumSettingsJson(
        R"({"inspection":{"itemDetails":true,"itemTooltip":false}})"
    );
    REQUIRE(tooltipOff.has_value());
    CHECK_FALSE(tooltipOff->itemDetails);

    auto const tooltipOn = model::hitboxdebug::parseLamiumSettingsJson(
        R"({"inspection":{"itemDetails":true,"itemTooltip":true}})"
    );
    REQUIRE(tooltipOn.has_value());
    CHECK(tooltipOn->itemDetails);

    auto const both = model::hitboxdebug::parseLamiumSettingsJson(
        R"({"overlays":{"hitboxes":true,"hitboxDistance":128},"inspection":{"itemDetails":false}})"
    );
    REQUIRE(both.has_value());
    CHECK(both->hitboxes);
    CHECK(both->hitboxDistance == doctest::Approx(128.0));
    CHECK_FALSE(both->itemDetails);
    CHECK_FALSE(model::hitboxdebug::parseLamiumSettingsJson(R"({"inspection":{"itemDetails":"yes"}})").has_value());
    CHECK_FALSE(model::hitboxdebug::parseLamiumSettingsJson(R"({"inspection":{"itemTooltip":"no"}})").has_value());
}

TEST_CASE("Crack overlay rectangular UVs pass packedRepeatUVQuads for rotated quads") {
    std::vector<model::Vertex> rotatedQuad{
        {{0.1f, 0.2f, 0.3f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
        {{1.4f, 0.5f, 0.8f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
        {{1.1f, 1.9f, 0.6f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
        {{-0.2f, 1.6f, 0.1f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
    };
    float const lenU = std::clamp(glm::length(rotatedQuad[1].pos - rotatedQuad[0].pos), 1e-4f, 64.f);
    float const lenV = std::clamp(glm::length(rotatedQuad[3].pos - rotatedQuad[0].pos), 1e-4f, 64.f);
    rotatedQuad[0].uv = {0.f, 0.f};
    rotatedQuad[1].uv = {lenU, 0.f};
    rotatedQuad[2].uv = {lenU, lenV};
    rotatedQuad[3].uv = {0.f, lenV};
    REQUIRE(lenU > 1.0f);
    REQUIRE(lenV > 1.0f);

    auto const split = model::packedRepeatUVQuads(rotatedQuad);
    CHECK(split.size() >= 16);
    CHECK(split.size() % 4 == 0);
    for (auto const& v : split) {
        CHECK(std::isfinite(v.uv.x));
        CHECK(std::isfinite(v.uv.y));
        CHECK(v.uv.x >= 0.f);
        CHECK(v.uv.x <= 1.f);
        CHECK(v.uv.y >= 0.f);
        CHECK(v.uv.y <= 1.f);
    }
}

TEST_CASE("TargetMinecart resource pack declares PBR capability, MERS texture set, and emissive bullseye materials") {
    auto const root = std::filesystem::path(TACZ_PROJECT_DIR);

    {
        std::ifstream f(root / "packs/resource_packs/tacz_rp/manifest.json");
        auto const    j = nlohmann::json::parse(f);
        REQUIRE(j.contains("capabilities"));
        auto const& caps = j.at("capabilities");
        REQUIRE(caps.is_array());
        CHECK(std::find(caps.begin(), caps.end(), "pbr") != caps.end());
    }
    {
        std::ifstream f(root / "packs/resource_packs/tacz_rp/textures/entity/target_minecart.texture_set.json");
        auto const    j   = nlohmann::json::parse(f);
        auto const&   set = j.at("minecraft:texture_set");
        CHECK(set.at("color") == "target_minecart_pbr");
        CHECK(set.at("metalness_emissive_roughness_subsurface") == "target_minecart_mers");
        CHECK(std::filesystem::exists(root / "packs/resource_packs/tacz_rp/textures/entity/target_minecart_pbr.png"));
        CHECK(std::filesystem::exists(root / "packs/resource_packs/tacz_rp/textures/entity/target_minecart_mers.png"));
    }
    {
        std::ifstream f(root / "packs/resource_packs/tacz_rp/entity/target_minecart.entity.json");
        auto const    j    = nlohmann::json::parse(f);
        auto const&   mats = j.at("minecraft:client_entity").at("description").at("materials");
        CHECK(mats.at("default") == "entity_alphatest");
        CHECK(mats.at("emissive") == "entity_emissive_alpha");
    }
    {
        std::ifstream f(root / "packs/resource_packs/tacz_rp/render_controllers/target_minecart.render_controllers.json");
        auto const    j = nlohmann::json::parse(f);
        auto const&   mats =
            j.at("render_controllers").at("controller.render.tacz.target_minecart").at("materials");
        REQUIRE(mats.is_array());
        bool hasCenter1 = false;
        bool hasCenter2 = false;
        for (auto const& m : mats) {
            if (m.contains("center_illuminated") && m.at("center_illuminated") == "Material.emissive") hasCenter1 = true;
            if (m.contains("center2_illuminated") && m.at("center2_illuminated") == "Material.emissive") hasCenter2 = true;
        }
        CHECK(hasCenter1);
        CHECK(hasCenter2);
    }
}

TEST_CASE("TargetMinecart bullseye pixels carry minimum nonzero alpha for entity_emissive_alpha") {
    std::filesystem::path const root{TACZ_PROJECT_DIR};
    std::ifstream               f(root / "packs/resource_packs/tacz_rp/textures/entity/target_minecart.png", std::ios::binary);
    REQUIRE(f.good());
    std::vector<uint8_t> const png(std::istreambuf_iterator<char>(f), {});
    REQUIRE(png.size() > 33);

    auto readU32 = [&](size_t off) -> uint32_t {
        return (uint32_t(png[off]) << 24) | (uint32_t(png[off + 1]) << 16) | (uint32_t(png[off + 2]) << 8)
             | uint32_t(png[off + 3]);
    };
    uint32_t             width = 0, height = 0;
    std::vector<uint8_t> idat;
    for (size_t pos = 8; pos + 12 <= png.size();) {
        uint32_t const len = readU32(pos);
        std::string const type(reinterpret_cast<char const*>(png.data() + pos + 4), 4);
        REQUIRE(pos + 12 + len <= png.size());
        if (type == "IHDR") {
            width  = readU32(pos + 8);
            height = readU32(pos + 12);
        } else if (type == "IDAT") {
            idat.insert(idat.end(), png.begin() + pos + 8, png.begin() + pos + 8 + len);
        } else if (type == "IEND") {
            break;
        }
        pos += 12 + len;
    }
    REQUIRE(width == 64);
    REQUIRE(height == 64);

    uLongf               rawSize = static_cast<uLongf>(height) * (1 + width * 4);
    std::vector<uint8_t> raw(rawSize);
    REQUIRE(uncompress(raw.data(), &rawSize, idat.data(), static_cast<uLongf>(idat.size())) == Z_OK);
    REQUIRE(rawSize == static_cast<uLongf>(height) * (1 + width * 4));

    std::vector<uint8_t> rgba(width * height * 4, 0);
    size_t const         stride = width * 4;
    auto                 paeth  = [](uint8_t a, uint8_t b, uint8_t c) -> uint8_t {
        int const p  = int(a) + int(b) - int(c);
        int const pa = std::abs(p - int(a));
        int const pb = std::abs(p - int(b));
        int const pc = std::abs(p - int(c));
        if (pa <= pb && pa <= pc) return a;
        if (pb <= pc) return b;
        return c;
    };
    for (uint32_t y = 0; y < height; ++y) {
        uint8_t const  filter = raw[y * (1 + stride)];
        uint8_t const* src    = &raw[y * (1 + stride) + 1];
        uint8_t*       dst    = &rgba[y * stride];
        uint8_t const* prev   = y > 0 ? &rgba[(y - 1) * stride] : nullptr;
        for (size_t i = 0; i < stride; ++i) {
            uint8_t const a = i >= 4 ? dst[i - 4] : 0;
            uint8_t const b = prev ? prev[i] : 0;
            uint8_t const c = (prev && i >= 4) ? prev[i - 4] : 0;
            uint8_t       recon = src[i];
            if (filter == 1) recon = uint8_t(recon + a);
            else if (filter == 2) recon = uint8_t(recon + b);
            else if (filter == 3) recon = uint8_t(recon + ((int(a) + int(b)) / 2));
            else if (filter == 4) recon = uint8_t(recon + paeth(a, b, c));
            dst[i] = recon;
        }
    }

    int redCount = 0;
    int bgZeroCount = 0;
    for (int y = 14; y <= 20; ++y) {
        for (int x = 18; x <= 24; ++x) {
            size_t const  idx = (size_t(y) * width + size_t(x)) * 4;
            uint8_t const r   = rgba[idx + 0];
            uint8_t const g   = rgba[idx + 1];
            uint8_t const b   = rgba[idx + 2];
            uint8_t const a   = rgba[idx + 3];
            if (r > 0) {
                CHECK(a == 3);
                ++redCount;
            } else {
                CHECK(g == 0);
                CHECK(b == 0);
                CHECK(a == 0);
                ++bgZeroCount;
            }
        }
    }
    CHECK(redCount == 17);
    CHECK(bgZeroCount == 32);
}

TEST_CASE("Pegboard and DisplayCase slot hit lookup handles tolerance and edge clamping") {
    using namespace tacz::model::blocks;

    // Corner pegboard face tolerance (kPlateThickness = 0.1875, north -> depth = 1 - z).
    CHECK(pegboardHitToSlot("north", PegboardShape::CornerLeft, {0.5, 0.5, 1.0 - (0.1875 + 0.008)}) == 10);
    CHECK_FALSE(pegboardHitToSlot("north", PegboardShape::CornerLeft, {0.5, 0.5, 1.0 - (0.1875 + 0.02)}).has_value());

    // Slight floating-point overshoot at slot boundaries is clamped instead of dropped.
    CHECK(pegboardHitToSlot("north", PegboardShape::Straight, {-5e-5, -5e-5, 0.8125}) == 0);
    CHECK(pegboardHitToSlot("north", PegboardShape::Straight, {1.0 + 5e-5, 1.0 + 5e-5, 0.8125}) == 15);
    CHECK_FALSE(pegboardHitToSlot("north", PegboardShape::Straight, {-2e-4, 0.5, 0.8125}).has_value());

    CHECK(displayCaseHitToSlot("north", {-5e-5, -5e-5, 0.75}) == 0);
    CHECK(displayCaseHitToSlot("north", {1.0 + 5e-5, 1.0 + 5e-5, 0.75}) == 15);
    CHECK_FALSE(displayCaseHitToSlot("north", {1.0 + 2e-4, 0.5, 0.75}).has_value());
}

TEST_CASE("Gun Pegboard item whitelist, blacklist, and #tag resolution obey Java priority") {
    using namespace tacz::model::blocks;
    std::vector<std::string> whitelist{"#minecraft:swords", "minecraft:spyglass"};
    std::vector<std::string> blacklist{"#forge:forbidden", "minecraft:wooden_sword"};
    auto swordTag = [](std::string_view tag) { return tag == "minecraft:swords"; };
    auto forbiddenTag = [](std::string_view tag) { return tag == "minecraft:swords" || tag == "forge:forbidden"; };

    CHECK(canPlaceOnPegboard("minecraft:diamond_sword", false, false, false, whitelist, blacklist, swordTag));
    CHECK_FALSE(canPlaceOnPegboard("minecraft:diamond_sword", false, false, false, whitelist, blacklist, forbiddenTag));
    CHECK_FALSE(canPlaceOnPegboard("minecraft:wooden_sword", false, false, false, whitelist, blacklist, swordTag));
    CHECK(canPlaceOnPegboard("minecraft:spyglass", false, false, false, whitelist, blacklist, [](std::string_view) {
        return false;
    }));
    CHECK_FALSE(canPlaceOnPegboard("minecraft:dirt", false, false, false, whitelist, blacklist, [](std::string_view) {
        return false;
    }));
    // Native/blacklist tag tacz:gun_pegboard/blacklist blocks even built-in guns
    CHECK_FALSE(canPlaceOnPegboard(
        "tacz:modern_kinetic_gun",
        true,
        false,
        false,
        whitelist,
        blacklist,
        [](std::string_view tag) { return tag == "tacz:gun_pegboard/blacklist"; }
    ));
}
