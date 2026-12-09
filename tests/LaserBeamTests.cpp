#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "gun/LaserColor.h"
#include "model/AttachmentPlacement.h"
#include "model/GeoModel.h"
#include "model/GunModelRules.h"
#include "model/LaserBeam.h"
#include "model/RefitButtons.h"
#include "model/RigidGunModel.h"
#include "model/ScopeWindow.h"

using namespace tacz;

namespace {

model::GeoModel makeSyntheticModel(std::vector<std::pair<std::string, std::string>> const& hierarchy,
                                   std::vector<std::string> const& cubeBones = {}) {
    nlohmann::json bones = nlohmann::json::array();
    for (auto const& [name, parent] : hierarchy) {
        nlohmann::json bone = {{"name", name}, {"pivot", {0, 0, 0}}};
        if (!parent.empty()) bone["parent"] = parent;
        if (std::find(cubeBones.begin(), cubeBones.end(), name) != cubeBones.end()) {
            bone["cubes"] = nlohmann::json::array({{{"origin", {0, 0, 0}}, {"size", {1, 1, 1}}, {"uv", {0, 0}}}});
        }
        bones.push_back(std::move(bone));
    }
    nlohmann::json doc = {
        {"format_version", "1.12.0"},
        {"minecraft:geometry",
         nlohmann::json::array({{{"description", {{"identifier", "geometry.test"}, {"texture_width", 16}, {"texture_height", 16}}},
                                 {"bones", std::move(bones)}}})}
    };
    return model::parseGeoModel(doc);
}

} // namespace

TEST_CASE("LaserConfig JSON parsing applies Java defaults and custom fields") {
    CHECK_FALSE(gun::laser::configOf(nlohmann::json::array()).has_value());
    CHECK_FALSE(gun::laser::configOf(nlohmann::json::object()).has_value());
    CHECK_FALSE(gun::laser::configOf(nlohmann::json{{"laser", nullptr}}).has_value());
    CHECK_FALSE(gun::laser::configOf(nlohmann::json{{"laser", "red"}}).has_value());
    CHECK_FALSE(gun::laser::configOf(nlohmann::json{{"laser", nlohmann::json::array()}}).has_value());

    auto defaults = gun::laser::configOf(nlohmann::json{{"laser", nlohmann::json::object()}});
    REQUIRE(defaults.has_value());
    CHECK(defaults->defaultColor == static_cast<int>(0xFFFF0000u));
    CHECK(defaults->canEdit == true);
    CHECK(defaults->length == 25);
    CHECK(defaults->width == doctest::Approx(0.008f));
    CHECK(defaults->thirdPersonLength == doctest::Approx(2.f));
    CHECK(defaults->thirdPersonWidth == doctest::Approx(0.008f));

    auto custom = gun::laser::configOf(nlohmann::json{
        {"laser",
         {{"default_color", "0x00FF80"},
          {"can_edit", false},
          {"length", 42},
          {"width", 0.015},
          {"third_person_length", 3.5},
          {"third_person_width", 0.012}}}
    });
    REQUIRE(custom.has_value());
    CHECK(custom->defaultColor == static_cast<int>(0xFF00FF80u));
    CHECK_FALSE(custom->canEdit);
    CHECK(custom->length == 42);
    CHECK(custom->width == doctest::Approx(0.015f));
    CHECK(custom->thirdPersonLength == doctest::Approx(3.5f));
    CHECK(custom->thirdPersonWidth == doctest::Approx(0.012f));

    auto hashAndStringBool = gun::laser::configOf(nlohmann::json{
        {"laser", {{"default_color", "#FF6161"}, {"can_edit", "false"}}}
    });
    REQUIRE(hashAndStringBool.has_value());
    CHECK(hashAndStringBool->defaultColor == static_cast<int>(0xFFFF6161u));
    CHECK_FALSE(hashAndStringBool->canEdit);

    auto badColor = gun::laser::configOf(nlohmann::json{
        {"laser", {{"default_color", "not_a_hex_color"}, {"can_edit", "true"}}}
    });
    REQUIRE(badColor.has_value());
    CHECK(badColor->defaultColor == static_cast<int>(0xFFFFFFFFu));
    CHECK(badColor->canEdit);
}

TEST_CASE("LaserConfig JSON parsing clamps or defaults negative, non-number and extreme values without NaN or Inf") {
    auto nonNumbers = gun::laser::configOf(nlohmann::json{
        {"laser",
         {{"length", "25"},
          {"width", nullptr},
          {"third_person_length", true},
          {"third_person_width", nlohmann::json::array({1, 2})},
          {"default_color", 12345}}}
    });
    REQUIRE(nonNumbers.has_value());
    CHECK(nonNumbers->defaultColor == static_cast<int>(0xFFFF0000u));
    CHECK(nonNumbers->length == 25);
    CHECK(nonNumbers->width == doctest::Approx(0.008f));
    CHECK(nonNumbers->thirdPersonLength == doctest::Approx(2.f));
    CHECK(nonNumbers->thirdPersonWidth == doctest::Approx(0.008f));

    auto negative = gun::laser::configOf(nlohmann::json{
        {"laser",
         {{"length", -15},
          {"width", -0.02},
          {"third_person_length", -4.0},
          {"third_person_width", -0.5}}}
    });
    REQUIRE(negative.has_value());
    CHECK(negative->length == 0);
    CHECK(std::isfinite(negative->width));
    CHECK(negative->width == doctest::Approx(-0.02f));
    CHECK(std::isfinite(negative->thirdPersonLength));
    CHECK(negative->thirdPersonLength == doctest::Approx(-4.f));
    CHECK(std::isfinite(negative->thirdPersonWidth));
    CHECK(negative->thirdPersonWidth == doctest::Approx(-0.5f));

    auto extreme = gun::laser::configOf(nlohmann::json{
        {"laser",
         {{"length", 1e30},
          {"width", 1e300},
          {"third_person_length", -1e300},
          {"third_person_width", std::numeric_limits<double>::max()}}}
    });
    REQUIRE(extreme.has_value());
    CHECK(extreme->length == std::numeric_limits<int>::max());
    CHECK(std::isfinite(extreme->width));
    CHECK(extreme->width == 0.f);
    CHECK(std::isfinite(extreme->thirdPersonLength));
    CHECK(extreme->thirdPersonLength == 0.f);
    CHECK(std::isfinite(extreme->thirdPersonWidth));
    CHECK(extreme->thirdPersonWidth == 0.f);

    nlohmann::json nonFiniteLaser = nlohmann::json::object();
    nonFiniteLaser["length"] = std::numeric_limits<double>::quiet_NaN();
    nonFiniteLaser["width"] = std::numeric_limits<double>::infinity();
    nonFiniteLaser["third_person_length"] = -std::numeric_limits<double>::infinity();
    nonFiniteLaser["third_person_width"] = std::numeric_limits<double>::quiet_NaN();
    auto nonFinite = gun::laser::configOf(nlohmann::json{{"laser", nonFiniteLaser}});
    REQUIRE(nonFinite.has_value());
    CHECK(nonFinite->length == 0);
    CHECK(std::isfinite(nonFinite->width));
    CHECK(nonFinite->width == 0.f);
    CHECK(std::isfinite(nonFinite->thirdPersonLength));
    CHECK(nonFinite->thirdPersonLength == 0.f);
    CHECK(std::isfinite(nonFinite->thirdPersonWidth));
    CHECK(nonFinite->thirdPersonWidth == 0.f);
}

TEST_CASE("Laser bone name predicates and synthetic GeoModel bone discovery preserve indices and order") {
    static_assert(model::laser::isGunLaserBone("laser_beam"));
    static_assert(!model::laser::isGunLaserBone("laser_beam_1"));
    static_assert(!model::laser::isGunLaserBone("laser_beam_"));
    static_assert(!model::laser::isGunLaserBone("laser"));
    static_assert(!model::laser::isGunLaserBone(""));

    CHECK(model::laser::isGunLaserBone("laser_beam"));
    for (std::string_view rejected : {"laser_beam_0", "laser_beam_1", "laser_beam_", "laser", "laser_pos", ""}) {
        CAPTURE(rejected);
        CHECK_FALSE(model::laser::isGunLaserBone(rejected));
    }

    static_assert(model::laser::isAttachmentLaserBone("laser_beam"));
    static_assert(model::laser::isAttachmentLaserBone("laser_beam_0"));
    static_assert(model::laser::isAttachmentLaserBone("laser_beam_12"));
    static_assert(!model::laser::isAttachmentLaserBone("laser_beam_"));
    static_assert(!model::laser::isAttachmentLaserBone("laser_beam_a"));
    static_assert(!model::laser::isAttachmentLaserBone("laser_beam_1a"));
    static_assert(!model::laser::isAttachmentLaserBone("laser_pos"));

    for (std::string_view accepted : {"laser_beam", "laser_beam_0", "laser_beam_1", "laser_beam_12", "laser_beam_09"}) {
        CAPTURE(accepted);
        CHECK(model::laser::isAttachmentLaserBone(accepted));
    }
    for (std::string_view rejected : {"laser_beam_", "laser_beam_a", "laser_beam_1a", "laser_beam_-1", "laser_pos", "laser", ""}) {
        CAPTURE(rejected);
        CHECK_FALSE(model::laser::isAttachmentLaserBone(rejected));
    }

    auto geo = makeSyntheticModel({
        {"root", ""},
        {"laser_beam_12", "root"},
        {"laser_beam_", "root"},
        {"housing", "root"},
        {"laser_beam", "housing"},
        {"laser_beam_1a", "housing"},
        {"laser_beam_0", "housing"},
        {"laser_pos", "root"},
    });
    CHECK(model::laser::gunLaserBone(geo) == geo.find("laser_beam"));
    CHECK(model::laser::gunLaserBone(geo) == 4);

    auto attachmentBones = model::laser::attachmentLaserBones(geo);
    std::vector<int> expected = {
        geo.find("laser_beam_12"),
        geo.find("laser_beam"),
        geo.find("laser_beam_0"),
    };
    CHECK(attachmentBones == expected);
    CHECK(attachmentBones == std::vector<int>{1, 4, 6});

    auto withoutLaser = makeSyntheticModel({{"root", ""}, {"laser_pos", "root"}, {"laser_beam_", "root"}});
    CHECK(model::laser::gunLaserBone(withoutLaser) == -1);
    CHECK(model::laser::attachmentLaserBones(withoutLaser).empty());
}

TEST_CASE("gunVisibility and attachmentVisibility hide laser beam bones while keeping ancestor visibility intact") {
    auto gunGeo = makeSyntheticModel(
        {
            {"root", ""},
            {"handguard_default", "root"},
            {"laser_beam", "handguard_default"},
            {"handguard_tactical", "root"},
            {"laser_beam_tactical_child", "handguard_tactical"},
        },
        {"root", "handguard_default", "laser_beam"});

    int const rootIdx = gunGeo.find("root");
    int const handguardIdx = gunGeo.find("handguard_default");
    int const laserIdx = gunGeo.find("laser_beam");
    REQUIRE(rootIdx >= 0);
    REQUIRE(handguardIdx >= 0);
    REQUIRE(laserIdx >= 0);

    for (bool laserInstalled : {false, true}) {
        CAPTURE(laserInstalled);
        model::GunRenderState state;
        state.attachments[4] = laserInstalled;
        auto visit = [&](model::Bone const& bone, model::Bone const* parent) {
            return model::gunVisibility(bone, parent, state);
        };
        CHECK(visit(gunGeo.bones[laserIdx], &gunGeo.bones[handguardIdx]) == model::Visit::Hide);

        auto rigid = model::compileRigidGunModel(gunGeo);
        model::BoneFrame frame;
        model::evaluateBoneFrame(gunGeo, rigid, {}, visit, frame);

        CHECK(frame.visible[rootIdx] == 1);
        if (!laserInstalled) {
            // Default handguard ancestor is drawn; laser_beam itself is hidden, while parentVisible stays true.
            CHECK(frame.visible[handguardIdx] == 1);
            CHECK(frame.parentVisible[laserIdx] == 1);
            CHECK(frame.visible[laserIdx] == 0);
            // Only root + handguard_default cubes (2 * 24 = 48 vertices) are emitted; laser_beam's cube is excluded.
            CHECK(model::flattenRigidGunModel(rigid, frame).size() == 48);
        } else {
            // Tactical attachment hides handguard_default, propagating parentVisible = 0 to its laser_beam child.
            CHECK(frame.visible[handguardIdx] == 0);
            CHECK(frame.parentVisible[laserIdx] == 0);
            CHECK(frame.visible[laserIdx] == 0);
            CHECK(model::flattenRigidGunModel(rigid, frame).size() == 24);
        }
    }

    model::Bone body{.name = "body"};
    model::Bone ocularRing{.name = "ocular_ring"};
    model::Bone beam{.name = "laser_beam"};
    model::Bone beam0{.name = "laser_beam_0"};
    model::Bone beam1{.name = "laser_beam_1"};
    CHECK(model::attachmentVisibility(body, nullptr) == model::Visit::Draw);
    CHECK(model::attachmentVisibility(ocularRing, nullptr) == model::Visit::Draw);
    CHECK(model::attachmentVisibility(beam, nullptr) == model::Visit::Hide);
    CHECK(model::attachmentVisibility(beam0, nullptr) == model::Visit::Hide);
    CHECK(model::attachmentVisibility(beam1, nullptr) == model::Visit::Hide);
}

TEST_CASE("firstPersonDimensions matches default laser config and rejects non-positive or non-finite dimensions") {
    auto def = model::laser::firstPersonDimensions(std::nullopt);
    REQUIRE(def.has_value());
    CHECK(def->length == doctest::Approx(25.f));
    CHECK(def->width == doctest::Approx(0.008f));

    gun::laser::Config custom;
    custom.length = 18;
    custom.width = 0.012f;
    auto dims = model::laser::firstPersonDimensions(custom);
    REQUIRE(dims.has_value());
    CHECK(dims->length == doctest::Approx(18.f));
    CHECK(dims->width == doctest::Approx(0.012f));

    for (int badLength : {0, -1, -25}) {
        CAPTURE(badLength);
        gun::laser::Config cfg;
        cfg.length = badLength;
        CHECK_FALSE(model::laser::firstPersonDimensions(cfg).has_value());
    }

    for (float badWidth : {0.f, -0.008f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                           -std::numeric_limits<float>::infinity()}) {
        gun::laser::Config cfg;
        cfg.width = badWidth;
        CHECK_FALSE(model::laser::firstPersonDimensions(cfg).has_value());
    }
}

TEST_CASE("thirdPersonDimensions uses third-person settings and rejects invalid dimensions") {
    auto const defaults = model::laser::thirdPersonDimensions();
    REQUIRE(defaults.has_value());
    CHECK(defaults->length == 2.f);
    CHECK(defaults->width == 0.008f);

    gun::laser::Config const custom{.length = 0, .width = 0.f, .thirdPersonLength = 3.5f, .thirdPersonWidth = 0.012f};
    auto const dimensions = model::laser::thirdPersonDimensions(custom);
    REQUIRE(dimensions.has_value());
    CHECK(dimensions->length == 3.5f);
    CHECK(dimensions->width == 0.012f);

    constexpr auto infinity = std::numeric_limits<float>::infinity();
    for (float invalid : {0.f, -0.5f, std::numeric_limits<float>::quiet_NaN(), infinity, -infinity}) {
        CAPTURE(invalid);
        auto config = custom;
        config.thirdPersonLength = invalid;
        CHECK(model::laser::thirdPersonDimensions(config) == std::nullopt);

        config = custom;
        config.thirdPersonWidth = invalid;
        CHECK(model::laser::thirdPersonDimensions(config) == std::nullopt);
    }
}

TEST_CASE("Laser beam uses the switchable additive material across all lighting backends") {
    CHECK(std::string_view(model::laser::AdditiveMaterial) == "entity_beam_additive");
    CHECK(std::string_view(model::laser::AdditiveMaterialGroupName) == "switchable");
    CHECK(model::laser::usesAdditiveMaterial(0)); // Normal
    CHECK(model::laser::usesAdditiveMaterial(1)); // RTX
    CHECK(model::laser::usesAdditiveMaterial(2)); // Deferred
}

TEST_CASE("unitBeamVertices builds a 32-vertex double-sided unit tube with fadeOut alpha and negated back normals") {
    for (bool fadeOut : {true, false}) {
        CAPTURE(fadeOut);
        auto const vertices = model::laser::unitBeamVertices(fadeOut);
        REQUIRE(vertices.size() == 32);
        float const expectedEndAlpha = fadeOut ? 0.f : 1.f;

        int zZeroCount = 0;
        int zMinusOneCount = 0;
        for (std::size_t side = 0; side < 4; ++side) {
            auto const* quad = vertices.data() + side * 8;
            glm::vec3 const n = quad[0].normal;
            CHECK(glm::length(n) == doctest::Approx(1.f));

            // Primary winding: [0,1] at z = 0 (u = 0, alpha = 1), [2,3] at z = -1 (u = 1, alpha = endAlpha).
            CHECK(quad[0].pos.z == 0.f);
            CHECK(quad[1].pos.z == 0.f);
            CHECK(quad[2].pos.z == -1.f);
            CHECK(quad[3].pos.z == -1.f);

            CHECK(quad[0].uv == glm::vec2(0.f, 0.f));
            CHECK(quad[1].uv == glm::vec2(0.f, 1.f));
            CHECK(quad[2].uv == glm::vec2(1.f, 1.f));
            CHECK(quad[3].uv == glm::vec2(1.f, 0.f));

            CHECK(quad[0].alpha == 1.f);
            CHECK(quad[1].alpha == 1.f);
            CHECK(quad[2].alpha == expectedEndAlpha);
            CHECK(quad[3].alpha == expectedEndAlpha);

            for (std::size_t i = 0; i < 4; ++i) {
                CHECK(quad[i].normal == n);
                // Opposite winding reverses vertex order and negates the normal.
                CHECK(quad[4 + i].pos == quad[3 - i].pos);
                CHECK(quad[4 + i].uv == quad[3 - i].uv);
                CHECK(quad[4 + i].alpha == quad[3 - i].alpha);
                CHECK(quad[4 + i].normal == -n);
            }

            // Adjacent sides share corners around the [-0.5, +0.5]^2 tube cross-section, with outward primary normal.
            auto const* nextQuad = vertices.data() + ((side + 1) % 4) * 8;
            CHECK(quad[1].pos == nextQuad[0].pos);
            glm::vec3 const edgeMid = 0.5f * (quad[0].pos + quad[1].pos);
            CHECK(glm::dot(edgeMid, n) == doctest::Approx(0.5f));
            CHECK(glm::dot(edgeMid, quad[4].normal) == doctest::Approx(-0.5f));
        }

        for (auto const& v : vertices) {
            CHECK((v.pos.x == -0.5f || v.pos.x == 0.5f));
            CHECK((v.pos.y == -0.5f || v.pos.y == 0.5f));
            CHECK((v.pos.z == 0.f || v.pos.z == -1.f));
            if (v.pos.z == 0.f) {
                ++zZeroCount;
                CHECK(v.uv.x == 0.f);
                CHECK(v.alpha == 1.f);
            } else {
                ++zMinusOneCount;
                CHECK(v.uv.x == 1.f);
                CHECK(v.alpha == expectedEndAlpha);
            }
        }
        CHECK(zZeroCount == 16);
        CHECK(zMinusOneCount == 16);
    }
}

TEST_CASE("normalizedRgb masks to 24-bit RGB and resolveColor prefers live preview over item color") {
    auto checkRgb = [](int input, glm::vec3 expected) {
        CAPTURE(input);
        auto actual = model::laser::normalizedRgb(input);
        CHECK(actual.r == doctest::Approx(expected.r).epsilon(1e-6));
        CHECK(actual.g == doctest::Approx(expected.g).epsilon(1e-6));
        CHECK(actual.b == doctest::Approx(expected.b).epsilon(1e-6));
    };

    checkRgb(0xFF0000, {1.f, 0.f, 0.f});
    checkRgb(static_cast<int>(0xFFFF0000u), {1.f, 0.f, 0.f});
    checkRgb(0x00FF80, {0.f, 1.f, 128.f / 255.f});
    checkRgb(static_cast<int>(0xFF00FF80u), {0.f, 1.f, 128.f / 255.f});
    checkRgb(0xFF6161, {1.f, 97.f / 255.f, 97.f / 255.f});
    checkRgb(static_cast<int>(0x7FFF6161u), {1.f, 97.f / 255.f, 97.f / 255.f});
    checkRgb(static_cast<int>(0xFF000000u), {0.f, 0.f, 0.f});
    checkRgb(-1, {1.f, 1.f, 1.f});

    int const itemColor = gun::laser::resolve(std::nullopt, gun::laser::Config{.defaultColor = static_cast<int>(0xFFFF6161u)});
    CHECK(model::laser::resolveColor(std::nullopt, itemColor) == static_cast<int>(0xFFFF6161u));
    CHECK(model::laser::resolveColor(0x00FF80, itemColor) == 0x00FF80);
    CHECK(model::laser::resolveColor(0x000000, itemColor) == 0x000000);
}

TEST_CASE("Laser color readers accept integer tags at the gun root and in the requested attachment slot") {
    constexpr std::string_view slotConstant = "LASER";
    constexpr int gunColor = -16711936;
    constexpr int attachmentColor = 0;
    nlohmann::json tags = {
        {"LaserColor", gunColor},
        {"AttachmentLASER", {{"tag", {{"LaserColor", attachmentColor}}}}},
    };
    gun::NbtReader const read = [&tags](auto const& path, auto const& key, int mode) -> nlohmann::json {
        auto const* compound = &std::as_const(tags);
        for (auto const& part : path) {
            auto const child = compound->find(part);
            if (child == compound->end() || !child->is_object()) return {};
            compound = &*child;
        }
        auto const value = compound->find(key);
        if (value == compound->end()) return {};
        if (mode == 1) return *value;
        if (value->is_object()) return 10;
        if (value->is_number_integer()) return 3;
        if (value->is_number_float()) return 6;
        if (value->is_string()) return 8;
        return {};
    };

    CHECK(gun::laser::readGunColor(read) == gunColor);
    CHECK(gun::laser::readAttachmentColor(read, slotConstant) == attachmentColor);
    CHECK(gun::laser::readAttachmentColor(read, "SCOPE") == std::nullopt);

    auto& attachmentTag = tags["AttachmentLASER"]["tag"];
    for (auto const& nonInteger : {nlohmann::json("42"), nlohmann::json(42.0)}) {
        CAPTURE(nonInteger);
        tags["LaserColor"] = nonInteger;
        attachmentTag["LaserColor"] = nonInteger;
        CHECK(gun::laser::readGunColor(read) == std::nullopt);
        CHECK(gun::laser::readAttachmentColor(read, slotConstant) == std::nullopt);
    }

    tags.erase("LaserColor");
    attachmentTag.erase("LaserColor");
    CHECK(gun::laser::readGunColor(read) == std::nullopt);
    CHECK(gun::laser::readAttachmentColor(read, slotConstant) == std::nullopt);
}

TEST_CASE("LaserEditor awaitingItemColor preserves live preview across server RTT until item NBT updates") {
    using namespace model::refitbuttons;

    LaserEditor editor;
    int const oldColor = static_cast<int>(0xFFFF0000u);
    auto initial = editor.show(4, "tacz:laser_peq15", oldColor, gun::laser::decode(oldColor));
    CHECK_FALSE(initial.dirty);
    CHECK_FALSE(initial.awaitingItemColor);
    CHECK(initial.seen == 0xFF0000);

    editor.set(4, Slider::Hue, 0.5);
    REQUIRE(editor.get(4).has_value());
    CHECK(editor.get(4)->dirty);
    CHECK_FALSE(editor.get(4)->awaitingItemColor);

    int const uploadedColor = gun::laser::encode(0.5, 1.0);
    REQUIRE(gun::laser::rgb(uploadedColor) != 0xFF0000);

    auto uploads = editor.takeDirty(-1);
    REQUIRE(uploads.size() == 1);
    CHECK(uploads[0].target == 4);
    CHECK(uploads[0].hue == doctest::Approx(0.5));
    CHECK(uploads[0].saturation == doctest::Approx(1.0));

    // Immediately after flushing uploads, awaitingItemColor is true while item NBT still reports oldColor.
    auto pending = editor.get(4);
    REQUIRE(pending.has_value());
    CHECK_FALSE(pending->dirty);
    CHECK(pending->awaitingItemColor);

    auto previewOf = [](LaserEditor::Entry const& entry) -> std::optional<int> {
        if (entry.dirty || entry.awaitingItemColor) return gun::laser::encode(entry.hue, entry.saturation);
        return std::nullopt;
    };
    CHECK(model::laser::resolveColor(previewOf(*pending), oldColor) == uploadedColor);

    // Re-showing the same target before the server RTT lands must NOT flicker back to oldColor.
    auto stillWaiting = editor.show(4, "tacz:laser_peq15", oldColor, gun::laser::decode(oldColor));
    CHECK_FALSE(stillWaiting.dirty);
    CHECK(stillWaiting.awaitingItemColor);
    CHECK(stillWaiting.hue == doctest::Approx(0.5));
    CHECK(model::laser::resolveColor(previewOf(stillWaiting), oldColor) == uploadedColor);

    // Once the server updates the item's LaserColor NBT to the uploaded color, awaitingItemColor clears.
    auto landed = editor.show(4, "tacz:laser_peq15", uploadedColor, gun::laser::decode(uploadedColor));
    CHECK_FALSE(landed.dirty);
    CHECK_FALSE(landed.awaitingItemColor);
    CHECK(landed.seen == gun::laser::rgb(uploadedColor));
    CHECK(landed.hue == doctest::Approx(0.5));
    CHECK_FALSE(previewOf(landed).has_value());
    CHECK(model::laser::resolveColor(previewOf(landed), uploadedColor) == uploadedColor);

    // Moving a slider away and back to the already-seen color does not leave awaitingItemColor stuck true.
    editor.set(4, Slider::Hue, 0.25);
    editor.set(4, Slider::Hue, 0.5);
    REQUIRE(editor.takeDirty(-1).size() == 1);
    REQUIRE(editor.get(4).has_value());
    CHECK_FALSE(editor.get(4)->awaitingItemColor);
}

TEST_CASE("Laser beam scope subtraction hides beam inside magnified scope window while keeping outside segments and red-dot visibility") {
    auto const unitVerts = model::laser::unitBeamQuadVertices();
    CHECK(unitVerts.size() == 32);
    CHECK(model::laser::beamFadeAlpha(0.0f, true) == doctest::Approx(1.0f));
    CHECK(model::laser::beamFadeAlpha(0.25f, true) == doctest::Approx(0.75f));
    CHECK(model::laser::beamFadeAlpha(1.0f, true) == doctest::Approx(0.0f));
    CHECK(model::laser::beamFadeAlpha(1.5f, true) == doctest::Approx(0.0f));
    CHECK(model::laser::beamFadeAlpha(1.0f, false) == doctest::Approx(1.0f));

    // Identity clip transform maps x,y directly in NDC and z in [-1, 0] -> w=1, positive-z inside [0, 1] after flip.
    // Use standard RH_ZO projection so beam z in [-1, 0] maps to camera front and NDC cleanly.
    glm::mat4 const proj = glm::perspectiveRH_ZO(glm::radians(70.0f), 1.0f, 0.05f, 100.0f);
    // Place emitter below-left and aim upward-right through screen center (0,0) across a centered scope window.
    glm::mat4 const beamModel =
        glm::translate(glm::mat4(1.0f), glm::vec3(-0.3f, -0.3f, -1.0f))
        * glm::rotate(glm::mat4(1.0f), glm::radians(-22.0f), glm::vec3(0.0f, 1.0f, 0.0f))
        * glm::rotate(glm::mat4(1.0f), glm::radians(22.0f), glm::vec3(1.0f, 0.0f, 0.0f))
        * glm::scale(glm::mat4(1.0f), glm::vec3(0.02f, 0.02f, 8.0f));
    glm::mat4 const clipFromBeam = proj * beamModel;

    // Magnified scope window centered around NDC [-0.25, 0.25] x [-0.25, 0.25] (CCW).
    model::scope::Window const magWindow{
        {{-0.25, -0.25}, {0.25, -0.25}, {0.25, 0.25}, {-0.25, 0.25}}
    };
    REQUIRE_FALSE(model::scope::disjoint(unitVerts, clipFromBeam, magWindow));
    auto const cut = model::scope::subtract(unitVerts, clipFromBeam, magWindow);
    CHECK(cut.stats.intersecting > 0);
    CHECK_FALSE(cut.clipped.empty());

    // Verify no emitted clipped vertex remains strictly inside the centered scope window.
    for (auto const& v : cut.clipped) {
        glm::vec4 const c = clipFromBeam * glm::vec4(v.pos, 1.0f);
        if (c.w > 1e-4f) {
            double const nx = static_cast<double>(c.x / c.w);
            double const ny = static_cast<double>(c.y / c.w);
            bool const   strictlyInside = (nx > -0.245 && nx < 0.245 && ny > -0.245 && ny < 0.245);
            CHECK_FALSE(strictlyInside);
        }
        CHECK(v.uv.x >= -1e-4f);
        CHECK(v.uv.x <= 1.0001f);
        CHECK(model::laser::beamFadeAlpha(v.uv.x, true) >= 0.0f);
        CHECK(model::laser::beamFadeAlpha(v.uv.x, true) <= 1.0f);
    }

    // Beam completely enclosed inside a large magnified scope window produces empty geometry.
    model::scope::Window const hugeWindow{
        {{-2.0, -2.0}, {2.0, -2.0}, {2.0, 2.0}, {-2.0, 2.0}}
    };
    auto const hiddenCut = model::scope::subtract(unitVerts, clipFromBeam, hugeWindow);
    CHECK(hiddenCut.untouched.empty());
    CHECK(hiddenCut.clipped.empty());

    // Red-dot / holo sight case: gunSubtractMask is empty, so all beam vertices remain untouched.
    model::scope::Window const emptyMask;
    CHECK(model::scope::disjoint(unitVerts, clipFromBeam, emptyMask));
    auto const redDotCut = model::scope::subtract(unitVerts, clipFromBeam, emptyMask);
    CHECK(redDotCut.clipped.empty());
    CHECK_FALSE(redDotCut.untouched.empty());

    // transformBeamVertices bakes non-uniform (width, width, length) scale and translation into vertices cleanly.
    auto const baked = model::laser::transformBeamVertices(unitVerts, beamModel);
    REQUIRE(baked.size() == unitVerts.size());
    for (size_t i = 0; i < baked.size(); ++i) {
        glm::vec3 const expected = glm::vec3(beamModel * glm::vec4(unitVerts[i].pos, 1.0f));
        CHECK(baked[i].pos.x == doctest::Approx(expected.x));
        CHECK(baked[i].pos.y == doctest::Approx(expected.y));
        CHECK(baked[i].pos.z == doctest::Approx(expected.z));
        CHECK(baked[i].uv == unitVerts[i].uv);
        CHECK(glm::length(baked[i].normal) == doctest::Approx(1.0f));
    }
}
