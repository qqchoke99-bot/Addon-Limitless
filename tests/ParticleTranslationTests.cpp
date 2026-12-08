#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "pack/GunPackLoader.h"
#include "pack/GunPackParser.h"
#include "pack/ParticleTranslation.h"

using namespace tacz;

namespace {

constexpr std::string_view runtimePrefix = "test_pack";

pack::GunPackRegistry const& defaultGunPack() {
    static auto const registry = [] {
        auto const packPath = std::filesystem::path(TACZ_PROJECT_DIR)
            / "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
        std::vector<std::unique_ptr<pack::PackSource>> packs;
        packs.push_back(pack::openFolderPack(packPath));
        pack::GunPackRegistry loaded;
        loaded.load(std::move(packs), [](auto const&) {}, [](auto const&) {});
        return loaded;
    }();
    return registry;
}

} // namespace

TEST_CASE("TACZ 1.2.0 muzzle flash and smoke translate from the default gun pack") {
    auto const& registry = defaultGunPack();
    struct Particle {
        char const* name;
        char const* texturePath;
        char const* bedrockMaterial;
        char const* runtimeDirectory;
        bool hasSbmSmokeDirection;
    };
    constexpr std::array particles{
        Particle{"muzzle_flash", "particle/flash_strip", "particles_add", "test_pack", false},
        Particle{"muzzle_flash_smoke", "particle/smoke_strip", "particles_add", "test_pack-lit-add", true},
    };
    for (auto const& particle : particles) {
        CAPTURE(std::string_view(particle.name));
        pack::ResourceId const id{"tacz", particle.name};
        REQUIRE(registry.particleDefinitions().contains(id));
        auto const text = registry.readParticleDefinition(id);
        REQUIRE(text);
        auto const raw = pack::parseJsonText(*text);

        auto const translated = pack::translateGunPackParticle(raw, runtimePrefix);
        REQUIRE(translated);
        CHECK(translated->identifier == id.toString());
        CHECK(translated->bedrockMaterial == particle.bedrockMaterial);
        CHECK(translated->hasSbmSmokeDirection == particle.hasSbmSmokeDirection);
        pack::ResourceId const textureId{"tacz", particle.texturePath};
        CHECK(translated->textureId == textureId);
        auto const runtimeTexturePath = std::string("textures/particle/tacz_runtime/")
            + particle.runtimeDirectory + "/tacz/" + textureId.path;
        CHECK(translated->runtimeTexturePath == runtimeTexturePath);

        auto const& components = translated->componentsJson;
        CHECK_FALSE(components.contains("sbm:fp_emitter_local_space"));
        CHECK(components.contains("minecraft:emitter_rate_instant"));
        CHECK(components.contains("minecraft:particle_appearance_billboard"));
        for (auto const& [name, component] : raw.at("particle_effect").at("components").items()) {
            CAPTURE(name);
            if (name.starts_with("sbm:")) {
                CHECK_FALSE(components.contains(name));
            } else if (name.starts_with("minecraft:")) {
                auto const translatedComponent = components.find(name);
                REQUIRE(translatedComponent != components.end());
                auto expected = component;
                if (particle.hasSbmSmokeDirection && name == "minecraft:emitter_shape_sphere") {
                    expected["direction"] = "outwards";
                    expected["offset"] = nlohmann::json::array({0, 0, 0});
                } else if (id.path == "muzzle_flash" && name == "minecraft:particle_lifetime_expression") {
                    REQUIRE(component.at("max_lifetime").is_number());
                    CHECK(component.at("max_lifetime") == 0.02);
                    expected["max_lifetime"] = 0.06;
                }
                CHECK(*translatedComponent == expected);
            }
        }
        if (particle.hasSbmSmokeDirection) {
            CHECK(components.at("minecraft:particle_initial_speed") == "v.smoke_vel == 0 ? 6 : v.smoke_vel * 6");
            CHECK(components.at("minecraft:particle_lifetime_expression").at("max_lifetime") == "math.random(0.12, 0.25)");
        }
    }
}

TEST_CASE("Directed smoke components use emitter direction and spread variables") {
    auto const baseComponents = pack::parseJsonText(R"({
        "minecraft:emitter_shape_sphere": {"radius": 0.1, "direction": "outwards"}
    })");
    auto const components = pack::makeDirectedSmokeComponents(baseComponents);
    auto expected = baseComponents;
    expected["minecraft:emitter_shape_sphere"]["direction"] = nlohmann::json::array({
        "v.sdx + math.random(-1, 1) * v.ssp",
        "v.sdy + math.random(-1, 1) * v.ssp",
        "v.sdz + math.random(-1, 1) * v.ssp",
    });
    CHECK(components == expected);
}

TEST_CASE("Gun pack particle materials map to Bedrock materials") {
    struct MaterialMapping {
        char const* source;
        char const* bedrock;
    };
    constexpr std::array materials{
        MaterialMapping{"energy_swirl", "particles_add"},
        MaterialMapping{"add", "particles_add"},
        MaterialMapping{"alpha", "particles_alpha"},
        MaterialMapping{"blend", "particles_blend"},
        MaterialMapping{"opaque", "particles_opaque"},
        MaterialMapping{"unknown", "particles_alpha"},
    };
    auto raw = pack::parseJsonText(R"({
        "particle_effect": {
            "description": {"identifier": "fixture:test", "basic_render_parameters": {}},
            "components": {}
        }
    })");
    auto& render = raw["particle_effect"]["description"]["basic_render_parameters"];
    for (auto const& material : materials) {
        CAPTURE(material.source);
        render["material"] = material.source;
        auto const translated = pack::translateGunPackParticle(raw, runtimePrefix);
        REQUIRE(translated);
        CHECK(translated->bedrockMaterial == material.bedrock);
    }
}

TEST_CASE("Gun pack particle translation rejects missing and invalid particle effects") {
    for (auto json : {
        R"({})",
        R"({"particle_effect": null})",
        R"({"particle_effect": []})",
        R"({"particle_effect": {"components": {}}})",
        R"({"particle_effect": {"description": {"identifier": "fixture:test"}}})",
        R"({"particle_effect": {"description": {"identifier": "fixture:test"}, "components": []}})"
    }) {
        CAPTURE(json);
        CHECK(pack::translateGunPackParticle(pack::parseJsonText(json), runtimePrefix) == std::nullopt);
    }
}

TEST_CASE("First-person world particle scale uses the FOV ratio within its limits") {
    CHECK(pack::firstPersonWorldParticleScale(60.f, 60.f) == 1.f);
    CHECK(pack::firstPersonWorldParticleScale(60.f, 90.f) == doctest::Approx(1.7320508f).epsilon(1e-6));
    CHECK(pack::firstPersonWorldParticleScale(70.f, 50.f) == 1.f);
    CHECK(pack::firstPersonWorldParticleScale(30.f, 140.f) == 2.5f);
}

TEST_CASE("First-person world particle scale defaults to one for invalid FOVs") {
    constexpr auto infinity = std::numeric_limits<float>::infinity();
    for (float invalid : {0.f, -10.f, 180.f, std::numeric_limits<float>::quiet_NaN(), infinity, -infinity}) {
        CAPTURE(invalid);
        CHECK(pack::firstPersonWorldParticleScale(invalid, 90.f) == 1.f);
        CHECK(pack::firstPersonWorldParticleScale(30.f, invalid) == 1.f);
    }
}

TEST_CASE("Smoke direction parser accepts a single angle object") {
    auto const raw = pack::parseJsonText(R"({
        "smoke_directions": {"plane_angle": 0, "out_angle": 90},
        "smoke_spread_angle": 90
    })");
    auto const config = pack::parseSmokeDirectionConfig(raw);
    REQUIRE(config);
    REQUIRE(config->count == 1);
    CHECK(config->angleMode);
    CHECK(config->spread == 90.f);
    CHECK(glm::length(config->directions[0] - glm::vec3(0.f, 0.f, -1.f)) == doctest::Approx(0.f).epsilon(1e-6));
}

TEST_CASE("Smoke direction parser keeps the first four lateral angles") {
    auto raw = pack::parseJsonText(R"({
        "smoke_directions": [
            {"plane_angle": 40, "out_angle": 0},
            {"plane_angle": -40, "out_angle": 0},
            {"plane_angle": 140, "out_angle": 0},
            {"plane_angle": -140, "out_angle": 0}
        ],
        "smoke_spread_angle": 12
    })");
    auto const config = pack::parseSmokeDirectionConfig(raw);
    REQUIRE(config);
    REQUIRE(config->count == 4);
    CHECK(config->angleMode);
    CHECK(config->spread == 12.f);

    raw["smoke_directions"].push_back({{"plane_angle", 0}, {"out_angle", 90}});
    auto const clamped = pack::parseSmokeDirectionConfig(raw);
    REQUIRE(clamped);
    REQUIRE(clamped->count == 4);
    for (std::size_t i = 0; i < config->count; ++i) {
        CAPTURE(i);
        auto const& direction = config->directions[i];
        CHECK(direction.z == doctest::Approx(0.f).epsilon(1e-6));
        CHECK(glm::length(direction) == doctest::Approx(1.f).epsilon(1e-6));
        CHECK(clamped->directions[i] == direction);
    }
}

TEST_CASE("Smoke direction parser normalizes legacy vectors and defaults their spread") {
    auto const single = pack::parseSmokeDirectionConfig(pack::parseJsonText(R"({
        "smoke_direction": [0, 2, 0],
        "smoke_spread": 0.6
    })"));
    REQUIRE(single);
    REQUIRE(single->count == 1);
    CHECK_FALSE(single->angleMode);
    CHECK(single->spread == 0.6f);
    CHECK(single->directions[0] == glm::vec3(0.f, 1.f, 0.f));

    auto const multiple = pack::parseSmokeDirectionConfig(pack::parseJsonText(R"({
        "smoke_direction": [[2, 0, 0], [-3, 0, 0]]
    })"));
    REQUIRE(multiple);
    REQUIRE(multiple->count == 2);
    CHECK_FALSE(multiple->angleMode);
    CHECK(multiple->spread == 0.35f);
    CHECK(multiple->directions[0] == glm::vec3(1.f, 0.f, 0.f));
    CHECK(multiple->directions[1] == glm::vec3(-1.f, 0.f, 0.f));
}

TEST_CASE("Smoke direction parser rejects out-of-range angles and invalid vectors") {
    for (auto json : {
        R"({"smoke_directions": {"plane_angle": 181, "out_angle": 0}})",
        R"({"smoke_directions": {"plane_angle": 0, "out_angle": 91}})",
        R"({"smoke_direction": [0, 0, 0]})",
        R"({"smoke_directions": []})",
        R"({"smoke_direction": []})"
    }) {
        CAPTURE(json);
        CHECK(pack::parseSmokeDirectionConfig(pack::parseJsonText(json)) == std::nullopt);
    }
}

TEST_CASE("TACZ 1.2.0 default gun displays preserve optional smoke directions") {
    auto const& registry = defaultGunPack();
    auto const* m4a1 = registry.gun({"tacz", "m4a1"});
    REQUIRE(m4a1);
    REQUIRE(m4a1->index.display);
    auto const* m4a1Display = registry.gunDisplay(*m4a1->index.display);
    REQUIRE(m4a1Display);
    REQUIRE(m4a1Display->muzzleFlash);
    auto const& config = m4a1Display->muzzleFlash->smokeDirection;
    REQUIRE(config);
    CHECK(config->count == 4);
    CHECK(config->angleMode);
    CHECK(config->spread == 12.f);

    auto const* hk416d = registry.gun({"tacz", "hk416d"});
    REQUIRE(hk416d);
    REQUIRE(hk416d->index.display);
    auto const* hk416dDisplay = registry.gunDisplay(*hk416d->index.display);
    REQUIRE(hk416dDisplay);
    REQUIRE(hk416dDisplay->muzzleFlash);
    CHECK(hk416dDisplay->muzzleFlash->smokeDirection == std::nullopt);
}

TEST_CASE("Smoke direction basis is orthonormal for a non-unit forward direction") {
    glm::vec3 const forward{3.f, 4.f, 12.f};
    auto const basis = pack::computeSmokeDirectionBasis(forward);
    REQUIRE(basis.valid);

    auto const unit = doctest::Approx(1.f).epsilon(1e-6);
    auto const zero = doctest::Approx(0.f).epsilon(1e-6);
    CHECK(glm::length(basis.dir) == unit);
    CHECK(glm::length(basis.u) == unit);
    CHECK(glm::length(basis.v) == unit);
    CHECK(glm::dot(basis.dir, glm::normalize(forward)) == unit);
    CHECK(glm::dot(basis.dir, basis.u) == zero);
    CHECK(glm::dot(basis.dir, basis.v) == zero);
    CHECK(glm::dot(basis.u, basis.v) == zero);
    CHECK(basis.v == glm::cross(basis.dir, basis.u));
}

TEST_CASE("Smoke direction basis uses positive X for either Z-axis direction") {
    for (float z : {-1.f, 1.f}) {
        CAPTURE(z);
        glm::vec3 const forward{0.f, 0.f, z};
        auto const basis = pack::computeSmokeDirectionBasis(forward);
        REQUIRE(basis.valid);
        CHECK(basis.dir == forward);
        CHECK(basis.u == glm::vec3(1.f, 0.f, 0.f));
        CHECK(basis.v == glm::cross(basis.dir, basis.u));
    }
}

TEST_CASE("Smoke direction basis rejects zero, tiny, and non-finite directions") {
    constexpr std::array directions{
        glm::vec3{0.f, 0.f, 0.f},
        glm::vec3{1e-7f, 0.f, 0.f},
        glm::vec3{0.f, std::numeric_limits<float>::quiet_NaN(), 0.f},
        glm::vec3{0.f, 0.f, std::numeric_limits<float>::infinity()},
    };
    for (auto const& forward : directions) {
        CAPTURE(forward.x);
        CAPTURE(forward.y);
        CAPTURE(forward.z);
        CHECK_FALSE(pack::computeSmokeDirectionBasis(forward).valid);
    }
}

TEST_CASE("Unconfigured world smoke directions use a 180-degree cone around forward") {
    glm::vec3 const right{0.f, 0.f, 1.f};
    glm::vec3 const up{0.8f, -0.6f, 0.f};
    glm::vec3 const back{3.f, 4.f, 0.f};
    auto const resolved = pack::resolveWorldSmokeDirections(std::nullopt, right, up, back);

    REQUIRE(resolved.count == 1);
    CHECK(resolved.angleMode);
    CHECK(resolved.spread == 180.f);
    CHECK(resolved.bases[0].valid);
    CHECK(glm::length(resolved.bases[0].dir - glm::normalize(-back)) == doctest::Approx(0.f).epsilon(1e-6));
}

TEST_CASE("World smoke directions rotate all four lateral directions into the world basis") {
    pack::SmokeDirectionConfig const config{
        .count = 4,
        .directions = {{
            {0.6f, 0.8f, 0.f},
            {0.6f, -0.8f, 0.f},
            {-0.6f, 0.8f, 0.f},
            {-0.6f, -0.8f, 0.f},
        }},
        .spread = 12.f,
        .angleMode = true,
    };
    auto const right = glm::normalize(glm::vec3(1.f, 1.f, 0.f));
    auto const up = glm::normalize(glm::vec3(-1.f, 1.f, 2.f));
    auto const back = glm::cross(right, up);
    auto const resolved = pack::resolveWorldSmokeDirections(config, right, up, back);

    REQUIRE(resolved.count == 4);
    CHECK(resolved.angleMode);
    CHECK(resolved.spread == 12.f);
    for (std::size_t i = 0; i < resolved.count; ++i) {
        CAPTURE(i);
        auto const& local = config.directions[i];
        auto const expected = glm::normalize(local.x * right + local.y * up + local.z * back);
        CHECK(resolved.bases[i].valid);
        CHECK(glm::length(resolved.bases[i].dir - expected) == doctest::Approx(0.f).epsilon(1e-6));
    }
}
