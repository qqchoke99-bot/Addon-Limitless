#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gun/ItemFrameRules.h"
#include "model/AmmoVisual.h"
#include "model/ItemCardMesh.h"
#include "model/ItemFrameTransform.h"
#include "model/PackItemTransforms.h"
#include "model/RigidGunModel.h"
#include "model/TaczBlocks.h"
#include "model/ThirdPersonPose.h"
#include "model/ThirdPersonTransform.h"
#include "pack/AttachmentAssets.h"
#include "pack/GunPackLoader.h"
#include "pack/GunPackParser.h"

using namespace tacz;

namespace {

std::filesystem::path defaultPackPath() {
    return std::filesystem::path(TACZ_PROJECT_DIR)
        / "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
}

class AmmoDisplayPack final : public pack::PackSource {
public:
    std::string const& name() const override { return mName; }

    std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> result;
        for (auto const& [path, text] : mFiles) {
            if (path.starts_with(prefix)) result.push_back(path);
        }
        return result;
    }

    std::optional<std::string> read(std::string_view path) const override {
        auto const it = mFiles.find(path);
        if (it == mFiles.end()) return std::nullopt;
        return it->second;
    }

private:
    std::string const mName = "Third-person ammo display fixtures";
    std::map<std::string, std::string, std::less<>> const mFiles{
        {"gunpack.meta.json", R"({"namespace":"fixture"})"},
        {"data/fixture/index/ammo/no_model.json", R"({"display":"fixture:no_model"})"},
        {"data/fixture/index/ammo/no_texture.json", R"({"display":"fixture:no_texture"})"},
        {"data/fixture/index/ammo/bad_scale.json", R"({"display":"fixture:bad_scale"})"},
        {"assets/fixture/display/ammo/no_model.json", R"({"texture":"tacz:ammo/uv/556x45","slot":"tacz:ammo/slot/556x45"})"},
        {"assets/fixture/display/ammo/no_texture.json", R"({"model":"tacz:ammo/556x45","slot":"tacz:ammo/slot/556x45"})"},
        {"assets/fixture/display/ammo/bad_scale.json", R"({
            "model": "tacz:ammo/556x45",
            "texture": "tacz:ammo/uv/556x45",
            "transform": {"scale": {"thirdperson": [0.4, "invalid", 0.4]}}
        })"},
    };
};

void checkFinitePlacement(glm::mat4 const& placement) {
    for (int column = 0; column < placement.length(); ++column) {
        for (int row = 0; row < placement[column].length(); ++row) {
            CAPTURE(column);
            CAPTURE(row);
            CHECK(std::isfinite(placement[column][row]));
        }
    }
}

void checkMatrix(glm::mat4 const& actual, glm::mat4 const& expected, double tolerance = 1e-6) {
    for (int column = 0; column < actual.length(); ++column) {
        for (int row = 0; row < actual[column].length(); ++row) {
            CAPTURE(column);
            CAPTURE(row);
            CHECK(actual[column][row] == doctest::Approx(expected[column][row]).epsilon(tolerance));
        }
    }
}

void checkVector(glm::vec3 const& actual, glm::vec3 const& expected) {
    for (int axis = 0; axis < actual.length(); ++axis) {
        CAPTURE(axis);
        CHECK(actual[axis] == doctest::Approx(expected[axis]).epsilon(1e-6));
    }
}

glm::mat4 bedrockItemRotation() {
    auto rotation = glm::rotate(glm::mat4(1.f), glm::radians(60.f), {0.f, 0.f, 1.f});
    rotation = glm::rotate(rotation, glm::radians(-90.f), {1.f, 0.f, 0.f});
    return glm::rotate(rotation, glm::radians(20.f), {0.f, 0.f, 1.f});
}

glm::mat4 javaItemInHandLayerRotation() {
    auto const rotation = glm::rotate(glm::mat4(1.f), glm::radians(-90.f), {1.f, 0.f, 0.f});
    return glm::rotate(rotation, glm::radians(180.f), {0.f, 1.f, 0.f});
}

model::GeoModel rotatedLocatorModel() {
    return model::parseGeoModel(pack::parseJsonText(R"({
        "format_version": "1.12.0",
        "minecraft:geometry": [{
            "description": {"texture_width": 16, "texture_height": 16},
            "bones": [
                {"name": "root", "pivot": [5, 18, -3]},
                {"name": "thirdperson_hand", "parent": "root", "pivot": [10, 9, 8], "rotation": [24, -36, 57]},
                {"name": "ground", "parent": "root", "pivot": [-4, 2, 6], "rotation": [-15, 30, 45]},
                {"name": "fixed", "parent": "root", "pivot": [7, 12, -5], "rotation": [35, 65, -20]}
            ]
        }]
    })"));
}

void checkLocatorOrigin(model::GeoModel const& geo, glm::mat4 const& placement, std::string const& name) {
    CAPTURE(name);
    auto const locator = geo.find(name);
    REQUIRE(locator >= 0);

    glm::mat4 restTransform(1.f);
    for (int bone : geo.path(locator)) {
        restTransform *= model::partTransform(geo.bones[bone]);
    }
    auto const restOrigin = restTransform * glm::vec4(0.f, 0.f, 0.f, 1.f);
    auto const placedOrigin = placement * restOrigin;
    CHECK(placedOrigin.x == doctest::Approx(0.f).epsilon(1e-5));
    CHECK(placedOrigin.y == doctest::Approx(0.f).epsilon(1e-5));
    CHECK(placedOrigin.z == doctest::Approx(0.f).epsilon(1e-5));
    CHECK(placedOrigin.w == doctest::Approx(1.f).epsilon(1e-5));
}

void checkCompiledItemIcon(model::GeoModel const& geo, std::size_t expectedQuads) {
    auto const rigid = model::compileRigidGunModel(geo);
    REQUIRE_FALSE(rigid.groups.empty());

    std::size_t quadCount = 0;
    for (auto const& group : rigid.groups) {
        auto const& vertices = group.vertices;
        REQUIRE(vertices.size() % 4 == 0);
        quadCount += vertices.size() / 4;
        for (std::size_t i = 0; i < vertices.size(); i += 4) {
            CAPTURE(i);
            auto const edge1 = vertices[i + 1].pos - vertices[i].pos;
            auto const diagonal = vertices[i + 2].pos - vertices[i].pos;
            auto const edge2 = vertices[i + 3].pos - vertices[i].pos;
            CHECK(glm::length(glm::cross(edge1, diagonal)) > 0.f);
            CHECK(glm::length(glm::cross(diagonal, edge2)) > 0.f);
        }
    }
    CHECK(quadCount == expectedQuads);
}

} // namespace

TEST_CASE("Item frame block names match exact Bedrock frame names") {
    CHECK(gun::isItemFrameBlockName("minecraft:frame"));
    CHECK(gun::isItemFrameBlockName("frame"));
    CHECK(gun::isItemFrameBlockName("minecraft:glow_frame"));
    CHECK(gun::isItemFrameBlockName("glow_frame"));

    CHECK_FALSE(gun::isItemFrameBlockName(""));
    CHECK_FALSE(gun::isItemFrameBlockName("minecraft:item_frame"));
    CHECK_FALSE(gun::isItemFrameBlockName("minecraft:stone"));
    CHECK_FALSE(gun::isItemFrameBlockName("minecraft:frame_extra"));
    CHECK_FALSE(gun::isItemFrameBlockName("FRAME"));
    CHECK_FALSE(gun::isItemFrameBlockName("other:frame"));
}

TEST_CASE("Item frame surfaces offset the item from the wall and point local negative Z outward on every face") {
    struct Face {
        glm::vec3 normal;
        float rotationDeg;
    };
    constexpr std::array<Face, 6> faces{{
        {{0.f, -1.f, 0.f}, 90.f}, // Down
        {{0.f, 1.f, 0.f}, -90.f}, // Up
        {{0.f, 0.f, -1.f}, 180.f}, // North
        {{0.f, 0.f, 1.f}, 0.f}, // South
        {{-1.f, 0.f, 0.f}, -90.f}, // West
        {{1.f, 0.f, 0.f}, 90.f}, // East
    }};
    constexpr float itemRotationDeg = 45.f;
    constexpr glm::mat4 identity(1.f);
    constexpr glm::vec3 scale(0.5f);
    auto const itemRotation = glm::rotate(identity, glm::radians(itemRotationDeg), {0.f, 0.f, 1.f});
    auto const itemFlip = glm::rotate(identity, glm::radians(180.f), {0.f, 1.f, 0.f});
    auto const itemScale = glm::scale(identity, scale);
    for (int facing = 0; facing < static_cast<int>(faces.size()); ++facing) {
        CAPTURE(facing);
        auto const& face = faces[facing];
        auto const origin = glm::vec3(0.5f) - (7.f / 16.f) * face.normal;
        auto const facingAxis = facing < 2 ? glm::vec3(1.f, 0.f, 0.f) : glm::vec3(0.f, 1.f, 0.f);
        auto const facingRotation = glm::rotate(identity, glm::radians(face.rotationDeg), facingAxis);
        auto const surface = model::itemFrameSurfaceTransform(facing, itemRotationDeg);
        checkVector(glm::vec3(surface[3]), origin);
        checkVector(glm::normalize(-glm::vec3(surface[2])), face.normal);
        checkVector(model::matrixBasisScale(surface), scale);
        checkMatrix(surface, glm::translate(identity, origin) * facingRotation * itemRotation * itemFlip * itemScale);
    }
}

TEST_CASE("Item frame surfaces fall back to North for invalid facings and zero for non-finite rotation") {
    auto const north = model::itemFrameSurfaceTransform(2, 45.f);
    for (int facing : {-1, 99}) {
        CAPTURE(facing);
        checkMatrix(model::itemFrameSurfaceTransform(facing, 45.f), north);
    }

    auto const unrotated = model::itemFrameSurfaceTransform(4, 0.f);
    constexpr auto infinity = std::numeric_limits<float>::infinity();
    for (float rotation : {std::numeric_limits<float>::quiet_NaN(), infinity, -infinity}) {
        CAPTURE(rotation);
        checkMatrix(model::itemFrameSurfaceTransform(4, rotation), unrotated);
    }
}

TEST_CASE("Third-person gun rendering requires a world pass without first-person or UI flags") {
    constexpr std::uint8_t firstPersonPass = 1 << 0;
    constexpr std::uint8_t worldPass = 1 << 1;
    constexpr std::uint8_t uiPass = 1 << 2;
    constexpr std::uint8_t inHand = 1 << 5;

    CHECK(model::isThirdPersonWorldPass(worldPass));
    CHECK(model::isThirdPersonWorldPass(worldPass | inHand));
    CHECK_FALSE(model::isThirdPersonWorldPass(firstPersonPass));
    CHECK_FALSE(model::isThirdPersonWorldPass(firstPersonPass | worldPass));
    CHECK_FALSE(model::isThirdPersonWorldPass(uiPass));
    CHECK_FALSE(model::isThirdPersonWorldPass(uiPass | worldPass));
    CHECK_FALSE(model::isThirdPersonWorldPass(0));

    CHECK(model::isThirdPersonPaperDollPass(uiPass));
    CHECK(model::isThirdPersonPaperDollPass(uiPass | inHand));
    CHECK(model::isThirdPersonPaperDollPass(uiPass | worldPass | inHand));
    CHECK_FALSE(model::isThirdPersonPaperDollPass(firstPersonPass));
    CHECK_FALSE(model::isThirdPersonPaperDollPass(firstPersonPass | uiPass));
    CHECK_FALSE(model::isThirdPersonPaperDollPass(worldPass));
    CHECK_FALSE(model::isThirdPersonPaperDollPass(0));
}

TEST_CASE("Third-person arm pose is invalid for empty animations") {
    CHECK_FALSE(model::computeThirdPersonArmPose("empty", 15.f, -20.f, 1.f).valid);
    CHECK_FALSE(model::computeThirdPersonArmPose("", 15.f, -20.f, 1.f).valid);
}

TEST_CASE("Default third-person arm pose interpolates with aim and follows the head angles") {
    struct AimSample {
        float progress;
        float pitchOffsetRad;
        float rightYawOffsetRad;
    };
    constexpr std::array samples{
        AimSample{0.f, 1.4f, 0.3f},
        AimSample{0.5f, 1.5f, 0.325f},
        AimSample{1.f, 1.6f, 0.35f},
    };
    constexpr float headPitchDeg = 15.f;
    constexpr float headYawDeg = -20.f;
    for (auto const& sample : samples) {
        CAPTURE(sample.progress);
        auto const pose = model::computeThirdPersonArmPose("default", headPitchDeg, headYawDeg, sample.progress);
        REQUIRE(pose.valid);
        auto const armPitch = headPitchDeg - glm::degrees(sample.pitchOffsetRad);
        checkVector(pose.rightArm, {armPitch, headYawDeg - glm::degrees(sample.rightYawOffsetRad), 0.f});
        checkVector(pose.leftArm, {armPitch, headYawDeg + glm::degrees(0.8f), 0.f});
    }
}

TEST_CASE("Third-person hold animation uses the unaimed pose at full aim") {
    auto const unaimed = model::computeThirdPersonArmPose("default", 15.f, -20.f, 0.f);
    auto const hold = model::computeThirdPersonArmPose("hold", 15.f, -20.f, 1.f);
    REQUIRE(hold.valid);
    checkVector(hold.rightArm, unaimed.rightArm);
    checkVector(hold.leftArm, unaimed.leftArm);
}

TEST_CASE("Third-person minigun holds at hip level through full aim") {
    constexpr float headPitchDeg = 15.f;
    constexpr float headYawDeg = -20.f;
    auto const unaimed = model::computeThirdPersonArmPose("minigun", headPitchDeg, headYawDeg, 0.f);
    auto const aimed = model::computeThirdPersonArmPose("minigun", headPitchDeg, headYawDeg, 1.f);

    REQUIRE(unaimed.valid);
    REQUIRE(aimed.valid);
    CHECK(unaimed.rightArm.x == doctest::Approx(-glm::degrees(0.1f)).epsilon(1e-6));
    CHECK(unaimed.leftArm.x == doctest::Approx(-glm::degrees(1.f)).epsilon(1e-6));
    CHECK(aimed.rightArm == unaimed.rightArm);
    CHECK(aimed.leftArm == unaimed.leftArm);
}

TEST_CASE("Unknown third-person animations use the default aim pose") {
    auto const aimed = model::computeThirdPersonArmPose("default", 15.f, -20.f, 1.f);
    auto const unknown = model::computeThirdPersonArmPose("unknown", 15.f, -20.f, 1.f);
    REQUIRE(unknown.valid);
    checkVector(unknown.rightArm, aimed.rightArm);
    checkVector(unknown.leftArm, aimed.leftArm);
}

TEST_CASE("Third-person arm pose replaces each non-finite input with zero") {
    constexpr float headPitchDeg = 15.f;
    constexpr float headYawDeg = -20.f;
    constexpr float aimProgress = 1.f;
    constexpr float infinity = std::numeric_limits<float>::infinity();
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(), infinity, -infinity}) {
        CAPTURE(invalid);
        auto const pitch = model::computeThirdPersonArmPose("default", invalid, headYawDeg, aimProgress);
        auto const zeroPitch = model::computeThirdPersonArmPose("default", 0.f, headYawDeg, aimProgress);
        REQUIRE(pitch.valid);
        CHECK(pitch.rightArm == zeroPitch.rightArm);
        CHECK(pitch.leftArm == zeroPitch.leftArm);

        auto const yaw = model::computeThirdPersonArmPose("default", headPitchDeg, invalid, aimProgress);
        auto const zeroYaw = model::computeThirdPersonArmPose("default", headPitchDeg, 0.f, aimProgress);
        REQUIRE(yaw.valid);
        CHECK(yaw.rightArm == zeroYaw.rightArm);
        CHECK(yaw.leftArm == zeroYaw.leftArm);

        auto const aim = model::computeThirdPersonArmPose("default", headPitchDeg, headYawDeg, invalid);
        auto const zeroAim = model::computeThirdPersonArmPose("default", headPitchDeg, headYawDeg, 0.f);
        REQUIRE(aim.valid);
        CHECK(aim.rightArm == zeroAim.rightArm);
        CHECK(aim.leftArm == zeroAim.leftArm);

        for (auto const& pose : {pitch, yaw, aim}) {
            for (int axis = 0; axis < pose.rightArm.length(); ++axis) {
                CAPTURE(axis);
                CHECK(std::isfinite(pose.rightArm[axis]));
                CHECK(std::isfinite(pose.leftArm[axis]));
            }
        }
    }
}

TEST_CASE("Third-person gun scale requires positive finite values on all axes") {
    constexpr glm::vec3 unitScale(1.f);
    constexpr std::array validScale{0.6f, 0.6f, 0.6f};
    CHECK(model::sanitizeTransformScale(std::nullopt) == unitScale);
    CHECK(model::sanitizeTransformScale(validScale) == glm::vec3(0.6f));

    for (auto invalid : {0.f, -0.6f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        for (std::size_t axis = 0; axis < validScale.size(); ++axis) {
            CAPTURE(invalid);
            CAPTURE(axis);
            auto scale = validScale;
            scale[axis] = invalid;
            CHECK(model::sanitizeTransformScale(scale) == unitScale);
        }
    }
}

TEST_CASE("Matrix basis normalization preserves rotated axes, translation, and column w components") {
    constexpr glm::vec3 scale(0.375f, 0.5f, 0.25f);
    // This rotation permutes the axes exactly, so the basis lengths can use exact comparisons.
    glm::mat4 const rotation(
        {0.f, -1.f, 0.f, 0.f}, {0.f, 0.f, 1.f, 0.f}, {-1.f, 0.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 1.f}
    );
    auto const translation = glm::translate(glm::mat4(1.f), {1.5f, -2.f, 0.75f});
    auto transform = translation * rotation * glm::scale(glm::mat4(1.f), scale);
    transform[0].w = 0.125f;
    transform[1].w = -0.25f;
    transform[2].w = 0.5f;

    CHECK(model::matrixBasisScale(transform) == scale);
    auto const normalized = model::normalizeMatrixBasisScale(transform);
    CHECK(model::matrixBasisScale(normalized) == glm::vec3(1.f));
    CHECK(normalized[3] == transform[3]);
    for (int column = 0; column < 3; ++column) {
        CAPTURE(column);
        CHECK(glm::vec3(normalized[column]) == glm::vec3(rotation[column]));
        CHECK(normalized[column].w == transform[column].w);
    }
}

TEST_CASE("Matrix basis normalization leaves zero, tiny, and NaN columns untouched") {
    for (auto length : {0.f, 5e-5f, 1e-4f, std::numeric_limits<float>::quiet_NaN()}) {
        CAPTURE(length);
        auto transform = glm::scale(glm::mat4(1.f), {2.f, 3.f, 4.f});
        transform[1] = {0.f, length, 0.f, 0.5f};

        auto const normalized = model::normalizeMatrixBasisScale(transform);
        CHECK(normalized[0] == glm::vec4(1.f, 0.f, 0.f, 0.f));
        CHECK(normalized[2] == glm::vec4(0.f, 0.f, 1.f, 0.f));
        CHECK(normalized[3] == transform[3]);
        CHECK(normalized[1].x == transform[1].x);
        CHECK(normalized[1].z == transform[1].z);
        CHECK(normalized[1].w == transform[1].w);
        if (std::isnan(length)) {
            CHECK(std::isnan(normalized[1].y));
        } else {
            CHECK(normalized[1].y == length);
        }
    }
}

TEST_CASE("Third-person attachment placement applies the Java item display transform before the hand basis") {
    auto const expectedBasis = glm::scale(glm::translate(glm::mat4(1.f), {0.f, 1.5f, 0.f}), {-1.f, -1.f, 1.f});
    CHECK(model::thirdPersonHandBasis() == expectedBasis);

    // Java models/item/attachment.json has translation [0, 1, 1] in pixels and uniform scale 0.55.
    auto const translation = glm::translate(glm::mat4(1.f), {0.f, 1.f / 16.f, 1.f / 16.f});
    auto const scale = glm::scale(glm::mat4(1.f), glm::vec3(0.55f));
    CHECK(model::thirdPersonAttachmentPlacement() == translation * scale * model::thirdPersonHandBasis());
}

TEST_CASE("Ground attachment placement applies the Java ground display transform before the hand basis") {
    auto const translation = glm::translate(glm::mat4(1.f), {0.f, 2.f / 16.f, 0.f});
    auto const scale = glm::scale(glm::mat4(1.f), glm::vec3(0.5f));
    CHECK(model::groundAttachmentPlacement() == translation * scale * model::thirdPersonHandBasis());
}

TEST_CASE("First-person right hand anchor is a translation with an identity basis") {
    auto const expected = glm::translate(glm::mat4(1.f), {0.56f, -0.52f, -0.72f});
    checkMatrix(model::firstPersonRightHandAnchor(), expected);
}

TEST_CASE("First-person attachment placement applies the Java display transform at the right hand anchor") {
    glm::mat4 const identity(1.f);
    auto const translation = glm::translate(identity, {1.13f / 16.f, 3.2f / 16.f, 1.13f / 16.f});
    auto const yaw = glm::rotate(identity, glm::radians(-90.f), {0.f, 1.f, 0.f});
    auto const roll = glm::rotate(identity, glm::radians(25.f), {0.f, 0.f, 1.f});
    auto const scale = glm::scale(identity, glm::vec3(0.68f));
    auto const expected = model::firstPersonRightHandAnchor() * translation * yaw * roll * scale
        * model::thirdPersonHandBasis();
    checkMatrix(model::firstPersonAttachmentPlacement(), expected);
}

TEST_CASE("First-person ammo placement applies the Java display scale at the right hand anchor") {
    auto const scale = glm::scale(glm::mat4(1.f), glm::vec3(0.5f));
    auto const expected = model::firstPersonRightHandAnchor() * scale * model::thirdPersonHandBasis();
    checkMatrix(model::firstPersonAmmoPlacement(), expected);
}

TEST_CASE("Fixed attachment placement applies the Java fixed display rotation before the attachment renderer") {
    glm::mat4 const identity(1.f);
    auto const display = glm::rotate(identity, glm::radians(180.f), {0.f, 1.f, 0.f});
    auto const translation = glm::translate(identity, {0.f, 1.5f, 0.f});
    auto const scale = glm::scale(identity, {-1.f, -1.f, 1.f});
    auto const rendererRotation = glm::rotate(identity, glm::radians(-90.f), {0.f, 1.f, 0.f});
    checkMatrix(model::fixedAttachmentPlacement(), display * translation * scale * rendererRotation);
}

TEST_CASE("Default third-person hand alignment has zero translation and rotation") {
    CHECK(model::handAlignmentMatrix({}) == glm::mat4(1.f));

    auto const alignment = model::defaultThirdPersonHandAlignment();
    CHECK(alignment.translation == glm::vec3(0.f));
    CHECK(alignment.rotationDeg == glm::vec3(0.f));
    CHECK(model::handAlignmentMatrix(alignment) == glm::mat4(1.f));
}

TEST_CASE("Third-person hand basis conversion is a proper rotation from Bedrock to Java") {
    auto const rotation = model::bedrockToJavaThirdPersonHandRotation();
    checkMatrix(glm::transpose(rotation) * rotation, glm::mat4(1.f));
    CHECK(glm::determinant(glm::mat3(rotation)) == doctest::Approx(1.f).epsilon(1e-6));
    checkMatrix(bedrockItemRotation() * rotation, javaItemInHandLayerRotation());
}

TEST_CASE("Third-person Java hand matrix restores player scale and moves the item to the right hand palm") {
    constexpr float playerScale = 0.9375f;
    constexpr glm::vec3 handBoneOffset(-5.f / 16.f, 0.f, 0.f);
    constexpr glm::vec3 rawTranslation(1.5f, -2.f, 0.75f);
    auto const translation = glm::translate(glm::mat4(1.f), rawTranslation);
    auto const bedrockScale = glm::scale(glm::mat4(1.f), glm::vec3(playerScale * 0.375f));
    auto const javaScale = glm::scale(glm::mat4(1.f), glm::vec3(playerScale));
    auto const rotatedBone = glm::rotate(glm::mat4(1.f), glm::radians(90.f), {0.f, 0.f, 1.f});

    for (auto const& rightItemBoneSpace : {glm::mat4(1.f), rotatedBone}) {
        auto const rawWorldMatrix = translation * rightItemBoneSpace * bedrockScale * bedrockItemRotation();
        auto const actual = model::thirdPersonJavaHandMatrix(rawWorldMatrix);
        auto const basisScale = model::matrixBasisScale(actual);
        for (int axis = 0; axis < basisScale.length(); ++axis) {
            CAPTURE(axis);
            CHECK(basisScale[axis] == doctest::Approx(playerScale).epsilon(1e-6));
        }

        auto const worldOffset = glm::mat3(rightItemBoneSpace) * (playerScale * handBoneOffset);
        auto const expectedTranslation = glm::translate(glm::mat4(1.f), rawTranslation + worldOffset);
        checkMatrix(actual, expectedTranslation * rightItemBoneSpace * javaItemInHandLayerRotation() * javaScale);
    }
}

TEST_CASE("Third-person Java hand matrix preserves arbitrary PaperDoll UI scales while undoing Bedrock item transforms") {
    constexpr glm::vec3 handBoneOffset(-5.f / 16.f, 0.f, 0.f);
    for (auto uiScaleVec : {glm::vec3(30.f, 30.f, 30.f), glm::vec3(30.f, -30.f, 30.f)}) {
        auto const rawUiMatrix = glm::translate(glm::mat4(1.f), {120.f, 80.f, 10.f})
            * glm::scale(glm::mat4(1.f), uiScaleVec)
            * glm::scale(glm::mat4(1.f), glm::vec3(model::BedrockThirdPersonItemScale))
            * bedrockItemRotation();
        auto const actual = model::thirdPersonJavaHandMatrix(rawUiMatrix);
        auto const expected = glm::translate(glm::mat4(1.f), {120.f, 80.f, 10.f})
            * glm::scale(glm::mat4(1.f), uiScaleVec)
            * glm::translate(glm::mat4(1.f), handBoneOffset)
            * javaItemInHandLayerRotation();
        checkMatrix(actual, expected, 1e-4);
    }
}

TEST_CASE("Offhand gun placement at zero body yaw matches the Java renderer translation and scale") {
    constexpr glm::vec3 feetRelCamera(1.5f, -2.f, 0.75f);
    constexpr std::array pos{3.f, 20.f, 3.5f};
    constexpr std::array rotate{0.f, 0.f, 60.f};
    constexpr std::array scale{0.5f, 0.5f, 0.75f};
    constexpr float playerScale = 0.9375f;
    auto const placement = model::offhandGunShowTransform(feetRelCamera, 0.f, false, pos, rotate, scale);

    // LivingEntityRenderer raises the origin by 1.501 blocks after flipping X and Y.
    // HumanoidOffhandRender then supplies the pixel offset and cancels 1.5 blocks of that lift.
    // At zero body yaw, the renderer's Y half-turn negates the resulting X and Z offsets.
    auto const expectedOffset = playerScale * glm::vec3(-pos[0] / 16.f, pos[1] / 16.f + 0.001f, -pos[2] / 16.f);
    checkFinitePlacement(placement);
    checkVector(glm::vec3(placement[3]), feetRelCamera + expectedOffset);
    CHECK(placement[3].w == 1.f);
    checkVector(model::matrixBasisScale(placement), playerScale * glm::vec3(scale[0], scale[1], scale[2]));
    CHECK(glm::determinant(glm::mat3(placement)) > 0.f);
}

TEST_CASE("Offhand gun placement follows body yaw around the feet on the world Y axis") {
    constexpr glm::vec3 feetRelCamera(1.5f, -2.f, 0.75f);
    constexpr pack::LayerGunShow show{};
    auto const zeroYaw = model::offhandGunShowTransform(feetRelCamera, 0.f, false, show.pos, show.rotate, show.scale);
    auto const quarterTurn = model::offhandGunShowTransform(feetRelCamera, 90.f, false, show.pos, show.rotate, show.scale);

    auto const offset = glm::vec3(zeroYaw[3]) - feetRelCamera;
    checkVector(glm::vec3(quarterTurn[3]) - feetRelCamera, {-offset.z, offset.y, offset.x});
}

TEST_CASE("Offhand gun placement lowers and tilts with the crouching body") {
    constexpr glm::vec3 feetRelCamera(1.5f, -2.f, 0.75f);
    constexpr pack::LayerGunShow show{};
    auto const standing = model::offhandGunShowTransform(feetRelCamera, 0.f, false, show.pos, show.rotate, show.scale);
    auto const crouching = model::offhandGunShowTransform(feetRelCamera, 0.f, true, show.pos, show.rotate, show.scale);

    checkFinitePlacement(crouching);
    CHECK(crouching[3].y < standing[3].y);
    CHECK(glm::abs(crouching[1].z - standing[1].z) > 0.1f);
}

TEST_CASE("Offhand layerGunShowInModelSpace is algebraically identical to offhandGunShowTransform for standing and sneaking") {
    constexpr glm::vec3 feetRelCamera(1.5f, -2.f, 0.75f);
    constexpr std::array<pack::LayerGunShow, 3> shows{{
        {{3.f, 20.f, 3.5f}, {0.f, 0.f, 60.f}, {0.5f, 0.5f, 0.5f}},     // HK416D offhand_show
        {{-5.f, 13.f, -2.f}, {-90.f, -35.f, 90.f}, {0.5f, 0.5f, 0.5f}}, // Deagle hotbar_show[0]
        {{-2.f, 18.f, 4.f}, {15.f, -25.f, 40.f}, {0.5f, 0.7f, 0.9f}},   // non-uniform scale & 3-axis rotate
    }};
    auto directReference = [](glm::vec3 feet, float bodyYawDeg, bool sneaking, pack::LayerGunShow const& show) {
        auto m = glm::translate(glm::mat4(1.f), feet);
        m = glm::rotate(m, glm::radians(180.f - bodyYawDeg), {0.f, 1.f, 0.f});
        m = glm::scale(m, glm::vec3(model::ThirdPersonPlayerScale));
        if (sneaking) {
            m = glm::translate(m, {0.f, 1.25f / 16.f, 9.f / 16.f});
            m = glm::rotate(m, glm::radians(-28.f), {1.f, 0.f, 0.f});
            m = glm::translate(m, {0.f, -2.f / 16.f, 0.f});
        }
        m = glm::scale(m, {-1.f, -1.f, 1.f});
        m = glm::translate(m, {0.f, -1.501f, 0.f});
        m = glm::translate(m, {-show.pos[0] / 16.f, 1.5f - show.pos[1] / 16.f, show.pos[2] / 16.f});
        m = glm::scale(m, {-show.scale[0], -show.scale[1], show.scale[2]});
        m = glm::rotate(m, glm::radians(show.rotate[2]), {0.f, 0.f, 1.f});
        m = glm::rotate(m, glm::radians(show.rotate[1]), {0.f, 1.f, 0.f});
        return glm::rotate(m, glm::radians(show.rotate[0]), {1.f, 0.f, 0.f});
    };

    for (float bodyYaw : {0.f, 45.f, 90.f, -135.f}) {
        auto worldModelRoot = glm::translate(glm::mat4(1.f), feetRelCamera);
        worldModelRoot = glm::rotate(worldModelRoot, glm::radians(180.f - bodyYaw), {0.f, 1.f, 0.f});
        worldModelRoot = glm::scale(worldModelRoot, glm::vec3(model::ThirdPersonPlayerScale));
        worldModelRoot = glm::scale(worldModelRoot, {-1.f, -1.f, 1.f});
        worldModelRoot = glm::translate(worldModelRoot, {0.f, -1.501f, 0.f});

        for (bool sneaking : {false, true}) {
            for (auto const& show : shows) {
                CAPTURE(bodyYaw);
                CAPTURE(sneaking);
                auto const composed = worldModelRoot
                    * model::layerGunShowInModelSpace(sneaking, show.pos, show.rotate, show.scale);
                auto const offhand = model::offhandGunShowTransform(
                    feetRelCamera, bodyYaw, sneaking, show.pos, show.rotate, show.scale);
                auto const reference = directReference(feetRelCamera, bodyYaw, sneaking, show);
                checkMatrix(composed, offhand, 1e-5);
                checkMatrix(composed, reference, 1e-5);
            }
        }
    }
}

TEST_CASE("PaperDoll slung gun placement preserves HudPlayerRenderer and LivePlayerRenderer scale, torso height, Z depth, and handedness") {
    constexpr pack::LayerGunShow hk416dOffhand{{3.f, 20.f, 3.5f}, {0.f, 0.f, 60.f}, {0.5f, 0.5f, 0.5f}};
    constexpr pack::LayerGunShow deagleHotbar0{{-5.f, 13.f, -2.f}, {-90.f, -35.f, 90.f}, {0.5f, 0.5f, 0.5f}};
    constexpr float playerScale = model::ThirdPersonPlayerScale;
    constexpr float feetEntityY = -1.5f * playerScale;

    struct RendererCase {
        char const* name;
        glm::vec3   origin;
        glm::vec3   scale;
    };
    constexpr std::array cases{
        RendererCase{"HudPlayerRenderer", {60.f, 80.f, 10.f}, {-15.f, 15.f, 15.f}},
        RendererCase{"LivePlayerRenderer", {120.f, 90.f, 0.f}, {-30.f, 30.f, 1.f}},
    };

    for (auto const& tc : cases) {
        CAPTURE(tc.name);
        auto const entry = glm::scale(glm::translate(glm::mat4(1.f), tc.origin), tc.scale);
        float const entryDetSign = glm::determinant(glm::mat3(entry)) < 0.f ? -1.f : 1.f;
        CHECK(entryDetSign < 0.f);

        for (float bodyYaw : {180.f, 0.f}) {
            CAPTURE(bodyYaw);
            auto const root = model::paperDollPlayerModelRoot(entry, {0.f, 0.f, 0.f}, bodyYaw);
            checkFinitePlacement(root);
            // Preserves caller's UI basis scale without normalization.
            checkVector(model::matrixBasisScale(root), glm::abs(tc.scale) * playerScale);
            CHECK((glm::determinant(glm::mat3(root)) < 0.f ? -1.f : 1.f) == entryDetSign);

            float const yawSign = bodyYaw == 180.f ? 1.f : -1.f;
            auto checkGun = [&](char const* gunName, pack::LayerGunShow const& show) {
                CAPTURE(gunName);
                auto const placed = root * model::layerGunShowInModelSpace(false, show.pos, show.rotate, show.scale);
                checkFinitePlacement(placed);
                // Entity space (neck at 0, feet at -1.5 * 0.9375) without spurious +1.5 block shift.
                glm::vec3 const entityOffset = playerScale * glm::vec3(
                    yawSign * (show.pos[0] / 16.f),
                    show.pos[1] / 16.f - 1.5f,
                    yawSign * (show.pos[2] / 16.f));
                CHECK(entityOffset.y < 0.f);
                CHECK(entityOffset.y > feetEntityY);

                glm::vec3 const expectedScreen = tc.origin + tc.scale * entityOffset;
                checkVector(glm::vec3(placed[3]), expectedScreen);
                CHECK((glm::determinant(glm::mat3(placed)) < 0.f ? -1.f : 1.f) == entryDetSign);
                if (tc.scale.z == 1.f) {
                    // LivePlayerRenderer non-uniform S(-30, 30, 1) keeps Z in O(1), not scaled by 30.
                    CHECK(std::abs(placed[3].z - tc.origin.z) < 1.f);
                }
                return placed;
            };

            auto const hkPlaced = checkGun("tacz:hk416d", hk416dOffhand);
            auto const deaglePlaced = checkGun("tacz:deagle", deagleHotbar0);
            // Back-slung rifle (pos.y=20) sits higher on torso than hip-holstered pistol (pos.y=13).
            CHECK(hkPlaced[3].y > deaglePlaced[3].y);
        }
    }
}

TEST_CASE("PaperDoll player model root applies damageOrGlidingXYDeg in Rx then Ry order") {
    auto const entry = glm::scale(glm::translate(glm::mat4(1.f), {120.f, 90.f, 0.f}), {-30.f, 30.f, 1.f});
    constexpr glm::vec3 actorPos{0.125f, -0.25f, 0.5f};
    constexpr float bodyYaw = 37.5f;
    constexpr float rotX = 35.f;
    constexpr float rotY = -50.f;

    auto const actual = model::paperDollPlayerModelRoot(entry, actorPos, bodyYaw, std::pair{rotX, rotY});
    auto expected = glm::translate(entry, actorPos);
    expected = glm::rotate(expected, glm::radians(180.f - bodyYaw), {0.f, 1.f, 0.f});
    expected = glm::rotate(expected, glm::radians(rotX), {1.f, 0.f, 0.f});
    expected = glm::rotate(expected, glm::radians(rotY), {0.f, 1.f, 0.f});
    expected = glm::scale(expected, {-1.f, -1.f, 1.f});
    expected = glm::scale(expected, glm::vec3(model::ThirdPersonPlayerScale));
    checkMatrix(actual, expected, 1e-4);

    // Reversed Ry then Rx order must differ for non-zero angles.
    auto reversed = glm::translate(entry, actorPos);
    reversed = glm::rotate(reversed, glm::radians(180.f - bodyYaw), {0.f, 1.f, 0.f});
    reversed = glm::rotate(reversed, glm::radians(rotY), {0.f, 1.f, 0.f});
    reversed = glm::rotate(reversed, glm::radians(rotX), {1.f, 0.f, 0.f});
    reversed = glm::scale(reversed, {-1.f, -1.f, 1.f});
    reversed = glm::scale(reversed, glm::vec3(model::ThirdPersonPlayerScale));
    float maxDiff = 0.f;
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) maxDiff = std::max(maxDiff, std::abs(actual[c][r] - reversed[c][r]));
    }
    CHECK(maxDiff > 1.f);

    // Zero Ry applies Rx only; zero pair matches nullopt.
    auto const rxOnly = model::paperDollPlayerModelRoot(entry, actorPos, bodyYaw, std::pair{rotX, 0.f});
    auto expectedRxOnly = glm::translate(entry, actorPos);
    expectedRxOnly = glm::rotate(expectedRxOnly, glm::radians(180.f - bodyYaw), {0.f, 1.f, 0.f});
    expectedRxOnly = glm::rotate(expectedRxOnly, glm::radians(rotX), {1.f, 0.f, 0.f});
    expectedRxOnly = glm::scale(expectedRxOnly, {-1.f, -1.f, 1.f});
    expectedRxOnly = glm::scale(expectedRxOnly, glm::vec3(model::ThirdPersonPlayerScale));
    checkMatrix(rxOnly, expectedRxOnly, 1e-4);

    auto const none = model::paperDollPlayerModelRoot(entry, actorPos, bodyYaw, std::nullopt);
    auto const zeroPair = model::paperDollPlayerModelRoot(entry, actorPos, bodyYaw, std::pair{0.f, 0.f});
    checkMatrix(zeroPair, none, 1e-6);
}

TEST_CASE("PaperDoll slung gun placement lowers and tilts forward when sneaking") {
    constexpr pack::LayerGunShow hk416dOffhand{{3.f, 20.f, 3.5f}, {0.f, 0.f, 60.f}, {0.5f, 0.5f, 0.5f}};
    constexpr pack::LayerGunShow deagleHotbar0{{-5.f, 13.f, -2.f}, {-90.f, -35.f, 90.f}, {0.5f, 0.5f, 0.5f}};

    for (auto const& uiScale : {glm::vec3{-15.f, 15.f, 15.f}, glm::vec3{-30.f, 30.f, 1.f}}) {
        auto const entry = glm::scale(glm::translate(glm::mat4(1.f), {100.f, 80.f, 0.f}), uiScale);
        auto const root = model::paperDollPlayerModelRoot(entry, {0.f, 0.f, 0.f}, 0.f);
        for (auto const& show : {hk416dOffhand, deagleHotbar0}) {
            auto const standing = root * model::layerGunShowInModelSpace(false, show.pos, show.rotate, show.scale);
            auto const crouching = root * model::layerGunShowInModelSpace(true, show.pos, show.rotate, show.scale);
            checkFinitePlacement(standing);
            checkFinitePlacement(crouching);
            CHECK(crouching[3].y < standing[3].y);
            // Measure forward tilt in unscaled model space to confirm -28 deg crouch pitch.
            auto const standModel = model::layerGunShowInModelSpace(false, show.pos, show.rotate, show.scale);
            auto const crouchModel = model::layerGunShowInModelSpace(true, show.pos, show.rotate, show.scale);
            float const dot = glm::dot(glm::normalize(glm::vec3(standModel[1])), glm::normalize(glm::vec3(crouchModel[1])));
            CHECK(dot < 0.99f);
        }
    }
}

TEST_CASE("PaperDoll player model root replaces non-finite inputs with zero") {
    auto const entry = glm::scale(glm::translate(glm::mat4(1.f), {60.f, 80.f, 10.f}), {-15.f, 15.f, 15.f});
    constexpr glm::vec3 validPos{0.25f, -0.5f, 0.75f};
    constexpr float validYaw = 45.f;
    constexpr std::pair<float, float> validRot{20.f, -30.f};
    constexpr auto inf = std::numeric_limits<float>::infinity();

    for (float invalid : {std::numeric_limits<float>::quiet_NaN(), inf, -inf}) {
        CAPTURE(invalid);
        for (int axis = 0; axis < 3; ++axis) {
            CAPTURE(axis);
            auto badPos = validPos;
            auto zeroPos = validPos;
            badPos[axis] = invalid;
            zeroPos[axis] = 0.f;
            auto const actual = model::paperDollPlayerModelRoot(entry, badPos, validYaw, validRot);
            checkFinitePlacement(actual);
            checkMatrix(actual, model::paperDollPlayerModelRoot(entry, zeroPos, validYaw, validRot));
        }

        auto const badYaw = model::paperDollPlayerModelRoot(entry, validPos, invalid, validRot);
        checkFinitePlacement(badYaw);
        checkMatrix(badYaw, model::paperDollPlayerModelRoot(entry, validPos, 0.f, validRot));

        auto const badRotX = model::paperDollPlayerModelRoot(entry, validPos, validYaw, std::pair{invalid, validRot.second});
        checkFinitePlacement(badRotX);
        checkMatrix(badRotX, model::paperDollPlayerModelRoot(entry, validPos, validYaw, std::pair{0.f, validRot.second}));

        auto const badRotY = model::paperDollPlayerModelRoot(entry, validPos, validYaw, std::pair{validRot.first, invalid});
        checkFinitePlacement(badRotY);
        checkMatrix(badRotY, model::paperDollPlayerModelRoot(entry, validPos, validYaw, std::pair{validRot.first, 0.f}));

        auto badEntry = entry;
        auto zeroEntry = entry;
        badEntry[3].x = invalid;
        zeroEntry[3].x = 0.f;
        auto const actualEntry = model::paperDollPlayerModelRoot(badEntry, validPos, validYaw, validRot);
        checkFinitePlacement(actualEntry);
        checkMatrix(actualEntry, model::paperDollPlayerModelRoot(zeroEntry, validPos, validYaw, validRot));
    }
}

TEST_CASE("Third-person hand alignment prepends translation and XYZ rotation to gun and attachment placement") {
    model::HandAlignment const alignment{{0.25f, -0.5f, 0.75f}, {90.f, 30.f, -90.f}};
    auto const cos30 = std::sqrt(3.f) / 2.f;
    // Columns of T * Rx(90) * Ry(30) * Rz(-90).
    glm::mat4 const expected(
        {0.f, 0.f, -1.f, 0.f}, {cos30, 0.5f, 0.f, 0.f}, {0.5f, -cos30, 0.f, 0.f}, {0.25f, -0.5f, 0.75f, 1.f}
    );
    checkMatrix(model::handAlignmentMatrix(alignment), expected);

    auto const geo = rotatedLocatorModel();
    constexpr std::array scale{0.6f, 0.8f, 0.5f};
    checkMatrix(model::thirdPersonPlacement(geo, scale, alignment), expected * model::thirdPersonPlacement(geo, scale));
    checkMatrix(model::thirdPersonAttachmentPlacement(alignment), expected * model::thirdPersonAttachmentPlacement());
}

TEST_CASE("Third-person hand alignment zeroes individual non-finite translation and rotation components") {
    model::HandAlignment const valid{{0.25f, -0.5f, 0.75f}, {25.f, -35.f, 45.f}};
    constexpr auto infinity = std::numeric_limits<float>::infinity();
    for (auto invalid : {std::numeric_limits<float>::quiet_NaN(), infinity, -infinity}) {
        CAPTURE(invalid);
        for (int axis = 0; axis < valid.translation.length(); ++axis) {
            CAPTURE(axis);
            auto input = valid;
            auto expected = valid;
            input.translation[axis] = invalid;
            expected.translation[axis] = 0.f;
            // Tolerance-based: with FMA contraction (GCC 15 / x86-64-v3) the two
            // inlined evaluations of the rotation factor can differ by 1 ULP.
            checkMatrix(model::handAlignmentMatrix(input), model::handAlignmentMatrix(expected));

            input = valid;
            expected = valid;
            input.rotationDeg[axis] = invalid;
            expected.rotationDeg[axis] = 0.f;
            checkMatrix(model::handAlignmentMatrix(input), model::handAlignmentMatrix(expected));
        }
    }
}

TEST_CASE("Third-person positioning inverse is identity for an empty bone path") {
    CHECK(model::thirdPersonPositioningInverse({}, {}, {0.6f, 0.8f, 0.5f}) == glm::mat4(1.f));
}

TEST_CASE("Third-person placement maps a rotated child bone to the hand origin with non-uniform scale") {
    auto const geo = rotatedLocatorModel();
    constexpr std::array scale{0.6f, 0.8f, 0.5f};
    checkLocatorOrigin(geo, model::thirdPersonPlacement(geo, scale), "thirdperson_hand");
}

TEST_CASE("Ground placement maps a rotated ground locator to the origin with non-uniform scale") {
    auto const geo = rotatedLocatorModel();
    constexpr std::array scale{0.6f, 0.8f, 0.5f};
    auto const placement = model::groundPlacement(geo, scale);
    checkLocatorOrigin(geo, placement, "ground");

    auto const basisScale = model::matrixBasisScale(placement);
    for (int axis = 0; axis < basisScale.length(); ++axis) {
        CAPTURE(axis);
        CHECK(basisScale[axis] == doctest::Approx(scale[axis]).epsilon(1e-6));
    }
}

TEST_CASE("Fixed placement maps a rotated fixed locator to the origin with non-uniform scale") {
    auto const geo = rotatedLocatorModel();
    constexpr std::array scale{0.6f, 0.8f, 0.5f};
    auto const placement = model::fixedPlacement(geo, scale);
    checkLocatorOrigin(geo, placement, "fixed");
    checkVector(model::matrixBasisScale(placement), {scale[0], scale[1], scale[2]});
}

TEST_CASE("TACZ 1.2.0 HK416D display loads hand, ground, fixed, offhand, and hotbar settings") {
    std::vector<std::unique_ptr<pack::PackSource>> packs;
    packs.push_back(pack::openFolderPack(defaultPackPath()));
    pack::GunPackRegistry registry;
    registry.load(std::move(packs), [](auto const&) {}, [](auto const&) {});

    auto const* gun = registry.gun({"tacz", "hk416d"});
    REQUIRE(gun);
    REQUIRE(gun->index.display);
    auto const* display = registry.gunDisplay(*gun->index.display);
    REQUIRE(display);
    CHECK(display->thirdPersonAnimation == "default");
    constexpr std::array expectedThirdPersonAndGround{0.6f, 0.6f, 0.6f};
    constexpr std::array expectedFixed{1.2f, 1.2f, 1.2f};
    CHECK(display->transformScale.thirdperson == expectedThirdPersonAndGround);
    CHECK(display->transformScale.ground == expectedThirdPersonAndGround);
    CHECK(display->transformScale.fixed == expectedFixed);
    CHECK(display->offhandShow.pos == std::array{3.f, 20.f, 3.5f});
    CHECK(display->offhandShow.rotate == std::array{0.f, 0.f, 60.f});
    CHECK(display->offhandShow.scale == std::array{0.5f, 0.5f, 0.5f});
    REQUIRE(display->hotbarShow.contains(0));
    auto const& hotbar = display->hotbarShow.at(0);
    CHECK(hotbar.pos == std::array{-3.f, 20.f, 3.f});
    CHECK(hotbar.rotate == std::array{-180.f, 0.f, 120.f});
    CHECK(hotbar.scale == std::array{0.5f, 0.5f, 0.5f});

    REQUIRE(display->model);
    auto const geometry = registry.readFile(pack::assetPath(*display->model, "geo_models", ".json"));
    REQUIRE(geometry);
    auto const geo = model::parseGeoModel(pack::parseJsonText(*geometry));
    auto const placement = model::thirdPersonPlacement(geo, display->transformScale.thirdperson);
    checkFinitePlacement(placement);
    checkLocatorOrigin(geo, placement, "thirdperson_hand");

    auto const ground = model::groundPlacement(geo, display->transformScale.ground);
    checkFinitePlacement(ground);
    checkLocatorOrigin(geo, ground, "ground");

    auto const fixed = model::fixedPlacement(geo, display->transformScale.fixed);
    checkLocatorOrigin(geo, fixed, "fixed");
    checkVector(model::matrixBasisScale(fixed), glm::vec3(1.2f));
}

TEST_CASE("TACZ 1.2.0 Deagle display defaults its third-person animation and loads hotbar settings") {
    std::vector<std::unique_ptr<pack::PackSource>> packs;
    packs.push_back(pack::openFolderPack(defaultPackPath()));
    pack::GunPackRegistry registry;
    registry.load(std::move(packs), [](auto const&) {}, [](auto const&) {});

    auto const* gun = registry.gun({"tacz", "deagle"});
    REQUIRE(gun);
    REQUIRE(gun->index.display);
    auto const* display = registry.gunDisplay(*gun->index.display);
    REQUIRE(display);
    CHECK(display->thirdPersonAnimation == "default");
    REQUIRE(display->hotbarShow.contains(0));
    auto const& hotbar = display->hotbarShow.at(0);
    CHECK(hotbar.pos == std::array{-5.f, 13.f, -2.f});
    CHECK(hotbar.rotate == std::array{-90.f, -35.f, 90.f});
    CHECK(hotbar.scale == std::array{0.5f, 0.5f, 0.5f});
}

TEST_CASE("TACZ 1.2.0 556x45 ammo model assets load and align in hand, ground, and fixed placements") {
    std::vector<std::unique_ptr<pack::PackSource>> packs;
    packs.push_back(pack::openFolderPack(defaultPackPath()));
    pack::GunPackRegistry registry;
    registry.load(std::move(packs), [](auto const&) {}, [](auto const&) {});

    auto const assets = pack::loadAmmoModelAssets(registry, {"tacz", "556x45"});
    REQUIRE(assets);
    pack::ResourceId const expectedModel{"tacz", "ammo/556x45"};
    pack::ResourceId const expectedTexture{"tacz", "ammo/uv/556x45"};
    constexpr std::string_view pngSignature = "\x89PNG\r\n\x1a\n";
    constexpr std::array expectedScale{0.4f, 0.4f, 0.4f};
    constexpr std::array expectedFixed{0.75f, 0.75f, 0.75f};
    CHECK(assets->modelId == expectedModel);
    CHECK(assets->textureId == expectedTexture);
    CHECK_FALSE(assets->model.bones.empty());
    CHECK(assets->png.starts_with(pngSignature));
    CHECK(assets->thirdPersonScale == expectedScale);
    CHECK(assets->groundScale == expectedScale);
    CHECK(assets->fixedScale == expectedFixed);

    auto const placement = model::thirdPersonPlacement(assets->model, assets->thirdPersonScale);
    checkFinitePlacement(placement);
    checkLocatorOrigin(assets->model, placement, "thirdperson_hand");

    auto const ground = model::groundPlacement(assets->model, assets->groundScale);
    checkFinitePlacement(ground);
    checkLocatorOrigin(assets->model, ground, "ground");

    auto const fixed = model::fixedPlacement(assets->model, assets->fixedScale);
    checkLocatorOrigin(assets->model, fixed, "fixed");
    checkVector(model::matrixBasisScale(fixed), glm::vec3(0.75f));
    CHECK(pack::loadAmmoModelAssets(registry, {"tacz", "unknown_ammo"}) == std::nullopt);
}

TEST_CASE("Item icon geometry rejects invalid dimensions and short RGBA buffers") {
    constexpr std::array<std::uint8_t, 4> pixel{255, 255, 255, 255};
    for (int invalid : {0, -1}) {
        CAPTURE(invalid);
        CHECK(model::buildItemIconGeoModel(pixel, invalid, 1).bones.empty());
        CHECK(model::buildItemIconGeoModel(pixel, 1, invalid).bones.empty());
    }
    CHECK(model::buildItemIconGeoModel(std::span{pixel}.first<3>(), 1, 1).bones.empty());
}

TEST_CASE("Small item icons compile the opaque pixels into rigid geometry") {
    constexpr int size = 4;
    std::array<std::uint8_t, size * size * 4> rgba{};
    for (int y = 1; y < 3; ++y) {
        for (int x = 1; x < 3; ++x) {
            rgba[(y * size + x) * 4 + 3] = 255;
        }
    }

    auto const geo = model::buildItemIconGeoModel(rgba, size, size);
    REQUIRE(geo.bones.size() == 1);
    auto const& root = geo.bones.front();
    CHECK(root.name == "root");
    REQUIRE_FALSE(root.quads.empty());
    CHECK(std::ranges::all_of(root.quads, [](auto const& quad) {
        return std::ranges::all_of(quad.pos, [](auto const& pos) {
            return pos.x >= -4.f && pos.x <= 4.f && pos.y >= 12.f && pos.y <= 20.f;
        });
    }));
    checkCompiledItemIcon(geo, root.quads.size());
}

TEST_CASE("Large item icons compile as a single six-quad card") {
    constexpr int size = 80;
    std::vector<std::uint8_t> const rgba(size * size * 4, 255);

    auto const geo = model::buildItemIconGeoModel(rgba, size, size);
    REQUIRE(geo.bones.size() == 1);
    CHECK(geo.bones.front().name == "root");
    REQUIRE(geo.bones.front().quads.size() == 6);
    checkCompiledItemIcon(geo, 6);
}

TEST_CASE("Dropped item bob and spin follow the age and phase offset") {
    auto const initial = model::droppedItemBobSpin(0.f, 0.f);
    CHECK(initial.y == 0.25f);
    CHECK(initial.yawRad == 0.f);

    constexpr float ageTicks = 17.5f;
    constexpr float bobOffset = 0.75f;
    auto const pose = model::droppedItemBobSpin(ageTicks, bobOffset);
    CHECK(pose.y == doctest::Approx(std::sin(ageTicks * 0.1f + bobOffset) * 0.1f + 0.25f));
    CHECK(pose.yawRad == doctest::Approx(ageTicks * 0.05f + bobOffset));
}

TEST_CASE("Dropped item bob and spin replace each non-finite input with zero") {
    constexpr float ageTicks = 17.5f;
    constexpr float bobOffset = 0.75f;
    auto const zeroAge = model::droppedItemBobSpin(0.f, bobOffset);
    auto const zeroOffset = model::droppedItemBobSpin(ageTicks, 0.f);
    constexpr auto infinity = std::numeric_limits<float>::infinity();
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(), infinity, -infinity}) {
        CAPTURE(invalid);
        auto const invalidAge = model::droppedItemBobSpin(invalid, bobOffset);
        CHECK(invalidAge.y == zeroAge.y);
        CHECK(invalidAge.yawRad == zeroAge.yawRad);

        auto const invalidOffset = model::droppedItemBobSpin(ageTicks, invalid);
        CHECK(invalidOffset.y == zeroOffset.y);
        CHECK(invalidOffset.yawRad == zeroOffset.yawRad);
    }

    auto const bothInvalid = model::droppedItemBobSpin(std::numeric_limits<float>::quiet_NaN(), infinity);
    CHECK(bothInvalid.y == 0.25f);
    CHECK(bothInvalid.yawRad == 0.f);
}

TEST_CASE("Java tracer vertices form centered halo and core cubes with separate UV regions") {
    auto const vertices = model::ammo::buildJavaTracerVertices();
    REQUIRE(vertices.size() == 48);

    auto checkLayer = [](std::span<model::Vertex const> layer, float halfExtent, float minU, float maxU) {
        auto minPosition = layer.front().pos;
        auto maxPosition = minPosition;
        auto minUv = layer.front().uv;
        auto maxUv = minUv;
        for (std::size_t i = 0; i < layer.size(); ++i) {
            CAPTURE(i);
            auto const& vertex = layer[i];
            for (int axis = 0; axis < vertex.pos.length(); ++axis) {
                CAPTURE(axis);
                CHECK(std::isfinite(vertex.pos[axis]));
                CHECK(std::isfinite(vertex.normal[axis]));
            }
            CHECK(vertex.uv.x >= minU);
            CHECK(vertex.uv.x <= maxU);
            CHECK(vertex.uv.y >= 0.f);
            CHECK(vertex.uv.y <= 0.5f);
            minPosition = glm::min(minPosition, vertex.pos);
            maxPosition = glm::max(maxPosition, vertex.pos);
            minUv = glm::min(minUv, vertex.uv);
            maxUv = glm::max(maxUv, vertex.uv);
        }
        CHECK(minPosition == glm::vec3(-halfExtent));
        CHECK(maxPosition == glm::vec3(halfExtent));
        CHECK(minUv == glm::vec2(minU, 0.f));
        CHECK(maxUv == glm::vec2(maxU, 0.5f));
    };

    std::span<model::Vertex const> const mesh(vertices);
    checkLayer(mesh.first<24>(), 0.5f, 0.f, 0.5f);
    checkLayer(mesh.last<24>(), 7.f / 16.f, 0.5f, 1.f);
}

TEST_CASE("Third-person ammo model loading handles 2D displays and rejects malformed scale") {
    std::vector<std::unique_ptr<pack::PackSource>> packs;
    packs.push_back(pack::openFolderPack(defaultPackPath()));
    packs.push_back(std::make_unique<AmmoDisplayPack>());
    pack::GunPackRegistry registry;
    registry.load(std::move(packs), [](auto const&) {}, [](auto const&) {});

    for (auto name : {"no_model", "no_texture"}) {
        CAPTURE(name);
        pack::ResourceId const id{"fixture", name};
        auto const* entry = registry.ammo(id);
        REQUIRE(entry);
        REQUIRE(entry->index.display);
        CHECK(pack::loadAmmoModelAssets(registry, id) == std::nullopt);
    }

    pack::ResourceId const badScale{"fixture", "bad_scale"};
    auto const* entry = registry.ammo(badScale);
    REQUIRE(entry);
    REQUIRE(entry->index.display);
    CHECK_THROWS_AS(pack::loadAmmoModelAssets(registry, badScale), pack::ParseError);
}

TEST_CASE("Gun display leaves placement scales unset when transform or scale is absent") {
    for (auto json : {R"({})", R"({"transform": {}})"}) {
        CAPTURE(json);
        auto const display = pack::parseGunDisplay(pack::parseJsonText(json));
        CHECK_FALSE(display.transformScale.thirdperson);
        CHECK_FALSE(display.transformScale.ground);
        CHECK_FALSE(display.transformScale.fixed);
    }
}

TEST_CASE("Gun display uses the layer defaults when offhand_show is absent") {
    constexpr pack::LayerGunShow defaults{};
    CHECK(defaults.pos == std::array{-2.f, 20.f, 4.f});
    CHECK(defaults.rotate == std::array{0.f, 0.f, -30.f});
    CHECK(defaults.scale == std::array{0.6f, 0.6f, 0.6f});

    pack::GunDisplay const defaultDisplay{};
    auto const parsedDisplay = pack::parseGunDisplay(pack::parseJsonText(R"({})"));
    for (auto const* show : {&defaultDisplay.offhandShow, &parsedDisplay.offhandShow}) {
        CHECK(show->pos == defaults.pos);
        CHECK(show->rotate == defaults.rotate);
        CHECK(show->scale == defaults.scale);
    }
}

TEST_CASE("Behavior pack guns, attachments, and ammo allow offhand use") {
    auto const itemsPath = std::filesystem::path(TACZ_PROJECT_DIR) / "packs/behavior_packs/tacz_bp/items";
    for (auto fileName : {"modern_kinetic_gun.json", "attachment.json", "ammo.json"}) {
        CAPTURE(fileName);
        std::ifstream input(itemsPath / fileName);
        REQUIRE(input.is_open());
        auto const definition = nlohmann::json::parse(input);
        auto const& components = definition.at("minecraft:item").at("components");
        REQUIRE(components.contains("minecraft:allow_off_hand"));
        CHECK(components.at("minecraft:allow_off_hand") == true);
    }
}

TEST_CASE("Gun display rejects short and non-numeric transform scale arrays") {
    for (auto json : {
        R"({"transform": {"scale": {"thirdperson": [0.6, 0.6]}}})",
        R"({"transform": {"scale": {"thirdperson": ["0.6", 0.6, 0.6]}}})"
    }) {
        CAPTURE(json);
        CHECK_THROWS_AS(pack::parseGunDisplay(pack::parseJsonText(json)), pack::ParseError);
    }
}

TEST_CASE("SlungBodyPose crawling and swimming match Bedrock prone transform in 3P world and PaperDoll") {
    constexpr glm::vec3 feetRelCamera(1.5f, -2.f, 0.75f);
    constexpr pack::LayerGunShow hk416dOffhand{{3.f, 20.f, 3.5f}, {0.f, 0.f, 60.f}, {0.5f, 0.5f, 0.5f}};

    // Default SlungBodyPose matches bool sneaking overloads.
    for (bool sneaking : {false, true}) {
        model::SlungBodyPose const pose{.sneaking = sneaking};
        checkMatrix(
            model::layerGunShowInModelSpace(pose, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale),
            model::layerGunShowInModelSpace(sneaking, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale));
        checkMatrix(
            model::offhandGunShowTransform(feetRelCamera, 35.f, pose, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale),
            model::offhandGunShowTransform(feetRelCamera, 35.f, sneaking, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale));
    }

    auto referenceProneOffhand = [&](float bodyYawDeg, float swimAmount, float pitchDeg) {
        auto m = glm::translate(glm::mat4(1.f), feetRelCamera);
        m = glm::rotate(m, glm::radians(180.f - bodyYawDeg), {0.f, 1.f, 0.f});
        m = glm::scale(m, glm::vec3(model::ThirdPersonPlayerScale));
        float const pRad = glm::radians(pitchDeg);
        m = glm::translate(m, {0.f, (std::sin(pRad) * 17.f + 5.f) * swimAmount / 16.f, (std::cos(pRad) * 17.f) * swimAmount / 16.f});
        m = glm::rotate(m, glm::radians(-(90.f + pitchDeg) * swimAmount), {1.f, 0.f, 0.f});
        m = glm::scale(m, {-1.f, -1.f, 1.f});
        m = glm::translate(m, {0.f, -1.501f, 0.f});
        m = glm::translate(m, {-hk416dOffhand.pos[0] / 16.f, 1.5f - hk416dOffhand.pos[1] / 16.f, hk416dOffhand.pos[2] / 16.f});
        m = glm::scale(m, {-hk416dOffhand.scale[0], -hk416dOffhand.scale[1], hk416dOffhand.scale[2]});
        m = glm::rotate(m, glm::radians(hk416dOffhand.rotate[2]), {0.f, 0.f, 1.f});
        m = glm::rotate(m, glm::radians(hk416dOffhand.rotate[1]), {0.f, 1.f, 0.f});
        return glm::rotate(m, glm::radians(hk416dOffhand.rotate[0]), {1.f, 0.f, 0.f});
    };

    // Pure crawling ignores pitchDeg (horizontal prone).
    model::SlungBodyPose const crawlPose{.sneaking = true, .crawling = true, .swimming = false, .swimAmount = 1.f, .pitchDeg = 42.f};
    auto const crawlWorld = model::offhandGunShowTransform(feetRelCamera, 0.f, crawlPose, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale);
    checkFinitePlacement(crawlWorld);
    checkMatrix(crawlWorld, referenceProneOffhand(0.f, 1.f, 0.f), 1e-5);
    auto const standingWorld = model::offhandGunShowTransform(feetRelCamera, 0.f, false, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale);
    CHECK(crawlWorld[3].y < standingWorld[3].y);

    // Swimming uses clamped pitchDeg and partial swimAmount blend.
    model::SlungBodyPose const swimPose{.crawling = false, .swimming = true, .swimAmount = 0.5f, .pitchDeg = 30.f};
    auto const swimWorld = model::offhandGunShowTransform(feetRelCamera, 90.f, swimPose, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale);
    checkFinitePlacement(swimWorld);
    checkMatrix(swimWorld, referenceProneOffhand(90.f, 0.5f, 30.f), 1e-5);

    // Non-finite swimAmount and pitchDeg sanitize cleanly without NaNs.
    constexpr auto inf = std::numeric_limits<float>::infinity();
    model::SlungBodyPose const badSwim{.crawling = false, .swimming = true, .swimAmount = std::numeric_limits<float>::quiet_NaN(), .pitchDeg = inf};
    checkMatrix(
        model::layerGunShowInModelSpace(badSwim, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale),
        model::layerGunShowInModelSpace(false, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale));
    model::SlungBodyPose const badPitch{.crawling = false, .swimming = true, .swimAmount = 2.f, .pitchDeg = inf};
    checkMatrix(
        model::offhandGunShowTransform(feetRelCamera, 0.f, badPitch, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale),
        referenceProneOffhand(0.f, 1.f, 0.f), 1e-5);

    // PaperDoll: HUD mini-player uses SlungBodyPose while upright Inventory PaperDoll stays upright.
    auto const hudEntry = glm::scale(glm::translate(glm::mat4(1.f), {60.f, 80.f, 10.f}), {-15.f, 15.f, 15.f});
    auto const hudRoot = model::paperDollPlayerModelRoot(hudEntry, {0.f, 0.f, 0.f}, 0.f);
    auto const hudUpright = hudRoot * model::layerGunShowInModelSpace(model::SlungBodyPose{}, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale);
    auto const hudCrawling = hudRoot * model::layerGunShowInModelSpace(crawlPose, hk416dOffhand.pos, hk416dOffhand.rotate, hk416dOffhand.scale);
    checkFinitePlacement(hudCrawling);
    CHECK(hudCrawling[3].y < hudUpright[3].y);
}

TEST_CASE("2D attachment and ammo icon placements center at slot and hand anchors without Y offset") {
    auto xformPoint = [](glm::mat4 const& m, glm::vec3 p) {
        glm::vec4 const v = m * glm::vec4{p, 1.f};
        return glm::vec3{v.x, v.y, v.z};
    };
    auto checkNear = [](glm::vec3 a, glm::vec3 b, float eps = 1e-5f) {
        CHECK(std::abs(a.x - b.x) < eps);
        CHECK(std::abs(a.y - b.y) < eps);
        CHECK(std::abs(a.z - b.z) < eps);
    };

    // buildItemIconGeoModel centers at (0, 1.0, 0); 3D item bases center at (0, 1.5, 0).
    checkNear(xformPoint(model::slotIconBasis(), {0.f, 1.f, 0.f}), {0.f, 0.f, 0.f});
    checkNear(xformPoint(model::thirdPersonHandBasis(), {0.f, 1.5f, 0.f}), {0.f, 0.f, 0.f});

    // Display slot fixed icon alignment eliminates the +0.25 block (+1 slot) vertical offset.
    auto const slotWorld =
        model::blocks::displaySlotWorldMatrix("north", model::blocks::PegboardShape::Straight, 0, 0);
    glm::vec3 const iconSlotPos = xformPoint(slotWorld * model::fixedSlotIconPlacement(), {0.f, 1.f, 0.f});
    glm::vec3 const meshSlotPos = xformPoint(slotWorld * model::fixedAttachmentPlacement(), {0.f, 1.5f, 0.f});
    checkNear(iconSlotPos, meshSlotPos);
    glm::vec3 const buggyIconPos = xformPoint(slotWorld * model::fixedAttachmentPlacement(), {0.f, 1.f, 0.f});
    CHECK(buggyIconPos.y - iconSlotPos.y == doctest::Approx(0.25f).epsilon(1e-5f));

    // First-person, third-person, and ground icon placements match 3D anchor centers.
    checkNear(
        xformPoint(model::firstPersonAttachmentIconPlacement(), {0.f, 1.f, 0.f}),
        xformPoint(model::firstPersonAttachmentPlacement(), {0.f, 1.5f, 0.f})
    );
    checkNear(
        xformPoint(model::firstPersonAmmoIconPlacement(), {0.f, 1.f, 0.f}),
        xformPoint(model::firstPersonAmmoPlacement(), {0.f, 1.5f, 0.f})
    );
    auto const align = model::defaultThirdPersonHandAlignment();
    checkNear(
        xformPoint(model::thirdPersonAttachmentIconPlacement(align), {0.f, 1.f, 0.f}),
        xformPoint(model::thirdPersonAttachmentPlacement(align), {0.f, 1.5f, 0.f})
    );
    checkNear(
        xformPoint(model::groundAttachmentIconPlacement(), {0.f, 1.f, 0.f}),
        xformPoint(model::groundAttachmentPlacement(), {0.f, 1.5f, 0.f})
    );
    std::optional<std::array<float, 3>> const ammoTpScale{{0.55f, 0.55f, 0.55f}};
    std::optional<std::array<float, 3>> const ammoGroundScale{{0.5f, 0.5f, 0.5f}};
    checkFinitePlacement(model::thirdPersonAmmoIconPlacement(ammoTpScale, align));
    checkFinitePlacement(model::groundAmmoIconPlacement(ammoGroundScale));
}
