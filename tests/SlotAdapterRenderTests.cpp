#include <doctest/doctest.h>

#include <array>
#include <filesystem>
#include <limits>
#include <optional>

#include <glm/gtc/matrix_transform.hpp>

#include "gun/AllowAttachment.h"
#include "gun/SlotAdapters.h"
#include "model/AttachmentPlacement.h"
#include "model/ScopeWindow.h"
#include "pack/AttachmentAssets.h"
#include "pack/GunPackParser.h"

using namespace tacz;

namespace {

constexpr std::array<float, 3> RailHighOffset{0.f, 1.825f, 0.f};

void checkMatrix(glm::mat4 const& actual, glm::mat4 const& expected) {
    for (int column = 0; column < 4; ++column) {
        CAPTURE(column);
        for (int row = 0; row < 4; ++row) {
            CAPTURE(row);
            CHECK(actual[column][row] == doctest::Approx(expected[column][row]).epsilon(1e-6));
        }
    }
}

glm::mat4 restPath(model::GeoModel const& geometry, char const* locator) {
    int bone = geometry.find(locator);
    REQUIRE(bone >= 0);
    glm::mat4 transform(1.f);
    for (int index : geometry.path(bone)) {
        transform *= model::partTransform(geometry.bones[index]);
    }
    return transform;
}

pack::GunPackRegistry const& defaultPack120() {
    static const auto packs = [] {
        auto root = std::filesystem::path(TACZ_PROJECT_DIR) /
            "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
        std::vector<std::unique_ptr<pack::PackSource>> sources;
        sources.push_back(pack::openFolderPack(root));
        pack::GunPackRegistry registry;
        registry.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
        return registry;
    }();
    return packs;
}

}

TEST_CASE("Slot adapter mount offsets convert pixels to blocks with a flipped Y axis") {
    CHECK(model::attachmentMountOffset(std::nullopt) == glm::vec3(0.f));
    CHECK(model::attachmentMountOffset(RailHighOffset) == glm::vec3(0.f, -1.825f / 16.f, 0.f));
    CHECK(model::attachmentMountOffset(std::array{4.f, -8.f, 2.f}) == glm::vec3(0.25f, 0.5f, 0.125f));
}

TEST_CASE("Slot adapter mount offsets discard the full offset for any non-finite component") {
    constexpr float infinity = std::numeric_limits<float>::infinity();
    for (float invalid : {std::numeric_limits<float>::quiet_NaN(), infinity, -infinity}) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            CAPTURE(invalid);
            CAPTURE(axis);
            std::array pixels{4.f, -8.f, 2.f};
            pixels[axis] = invalid;
            CHECK(model::attachmentMountOffset(pixels) == glm::vec3(0.f));
        }
    }
}

TEST_CASE("Slot adapter attachment placement applies both translations in locator space") {
    const glm::mat4 identity(1.f);
    const auto rotatedLocator = glm::rotate(glm::translate(identity, {2.f, -3.f, 4.f}),
        glm::radians(60.f), glm::vec3(0.f, 0.f, 1.f));
    const auto attachmentRoot = glm::translate(identity, {0.f, -1.5f, 0.f});
    const auto railHigh = glm::translate(identity, {0.f, -1.825f / 16.f, 0.f});
    const auto arbitrary = glm::translate(identity, {0.25f, 0.5f, 0.125f});

    for (auto const& locator : {identity, rotatedLocator}) {
        CHECK(model::attachmentPlacement(locator, std::nullopt) == model::attachmentPlacement(locator));
        checkMatrix(model::attachmentPlacement(locator, RailHighOffset), locator * attachmentRoot * railHigh);
        checkMatrix(model::attachmentPlacement(locator, std::array{4.f, -8.f, 2.f}),
            locator * attachmentRoot * arbitrary);
    }
}

TEST_CASE("Slot adapter aim inverse returns the raised scope view to the eye origin") {
    const auto gun = model::parseGeoModel(pack::parseJsonText(R"({
        "format_version": "1.12.0",
        "minecraft:geometry": [{
            "description": {"texture_width": 16, "texture_height": 16},
            "bones": [
                {"name": "root", "pivot": [1, 2, 3], "rotation": [0, 20, 0]},
                {"name": "scope_pos", "parent": "root", "pivot": [2, 4, 5], "rotation": [15, 0, 0]}
            ]
        }]
    })"));
    const auto attachment = model::parseGeoModel(pack::parseJsonText(R"({
        "format_version": "1.12.0",
        "minecraft:geometry": [{
            "description": {"texture_width": 16, "texture_height": 16},
            "bones": [
                {"name": "root", "pivot": [2, 3, 4], "rotation": [0, 0, -25]},
                {"name": "scope_view", "parent": "root", "pivot": [1, 5, 10], "rotation": [0, 10, 0]}
            ]
        }]
    })"));

    // The gun and the attachment each have a 24-pixel root translation in the Java render path.
    const glm::mat4 identity(1.f);
    const auto gunScopePos = glm::translate(identity, {0.f, -1.5f, 0.f}) * restPath(gun, "scope_pos");
    const auto scopeView = restPath(attachment, "scope_view");
    const auto forward = model::attachmentPlacement(gunScopePos, RailHighOffset) * scopeView;
    const auto inverse = model::scope::aimInverse(gun, attachment, RailHighOffset);
    checkMatrix(inverse * forward, identity);

    const glm::vec4 eyeOrigin(0.f, 0.f, 0.f, 1.f);
    const auto raisedScopeView = forward * eyeOrigin;
    const auto eye = inverse * raisedScopeView;
    for (int axis = 0; axis < 4; ++axis) {
        CAPTURE(axis);
        CHECK(eye[axis] == doctest::Approx(eyeOrigin[axis]).epsilon(1e-6));
    }

    const auto unraisedInverse = model::scope::aimInverse(gun, attachment);
    CHECK(model::scope::aimInverse(gun, attachment, std::nullopt) == unraisedInverse);
    CHECK(model::scope::aimInverse(gun, attachment, std::array{0.f, 0.f, 0.f}) == unraisedInverse);
}

TEST_CASE("Slot adapter assets load high rail riser geometry, PNG, and mount offset from TACZ 1.2.0") {
    const auto assets = pack::loadSlotAdapterAssets(defaultPack120(), {"tacz", "riser_rail_high"});
    CHECK_FALSE(assets.model.bones.empty());
    REQUIRE_FALSE(assets.png.empty());
    CHECK(assets.png.starts_with("\x89PNG\r\n\x1a\n"));
    CHECK(assets.modelId.toString() == "tacz:attachment/riser_rail_high_geo");
    CHECK(assets.textureId.toString() == "tacz:attachment/uv/riser_rail_high");
    REQUIRE(assets.mountOffset.has_value());
    CHECK(*assets.mountOffset == RailHighOffset);
}

TEST_CASE("Slot adapter assets reject an unknown adapter ID") {
    CHECK_THROWS_AS(pack::loadSlotAdapterAssets(defaultPack120(), {"tacz", "missing_adapter"}), pack::ParseError);
}

TEST_CASE("Slot adapter refit filtering and effective rendering agree on the HK416D high rail riser") {
    auto const& packs = defaultPack120();
    auto const* gunEntry = packs.gun({"tacz", "hk416d"});
    REQUIRE(gunEntry);
    auto const gunId = gunEntry->id.toString();
    auto const& tags = packs.ruleTags();
    auto const& adapters = packs.adapterRules();
    constexpr auto riser = "tacz:riser_rail_high";
    constexpr auto sight = "tacz:sight_552";
    constexpr auto acog = "tacz:scope_acog_ta31";
    constexpr auto slot = "SCOPE";

    nlohmann::json gunNbt = {{"SlotAdapters", {{slot, riser}}}};
    gun::NbtReader read = [&gunNbt](auto const& path, auto const& key, int mode) -> nlohmann::json {
        nlohmann::json const* node = &gunNbt;
        for (auto const& part : path) {
            auto child = node->find(part);
            if (child == node->end() || !child->is_object()) return {};
            node = &*child;
        }
        auto value = node->find(key);
        if (value == node->end()) return {};
        if (mode == 0 && value->is_object()) return 10;
        if (value->is_string()) return mode == 0 ? nlohmann::json(8) : *value;
        return {};
    };
    const auto adapterAllow = gun::adapter::makeAdapterAllow(read, tags, adapters);
    auto const* allowedTypes = &gunEntry->data.allowAttachmentTypes;

    CHECK(gun::allowAttachment(gunId, sight, slot, tags, allowedTypes, adapterAllow));
    CHECK(gun::adapter::effective(gunId, slot, sight, read, tags, adapters) == riser);
    CHECK_FALSE(gun::allowAttachment(gunId, acog, slot, tags, allowedTypes, adapterAllow));
    CHECK(gun::adapter::effective(gunId, slot, acog, read, tags, adapters) == std::nullopt);

    gunNbt["SlotAdapters"].erase(slot);
    CHECK(gun::allowAttachment(gunId, acog, slot, tags, allowedTypes, adapterAllow));
}
