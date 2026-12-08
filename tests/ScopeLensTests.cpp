#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "model/ScopeLens.h"
#include "model/ScopeLensPass.h"
#include "model/SettingsLayout.h"

using namespace tacz::model;
using namespace tacz::model::scope;

TEST_CASE("ScopeLensConfig parsing uses Java defaults, clamps, hex tint, and vision modes") {
    {
        auto const cfg = parseScopeLensConfig(nlohmann::json::object());
        CHECK(cfg.distortion == doctest::Approx(0.05f));
        CHECK(cfg.aberration == doctest::Approx(0.007f));
        CHECK(cfg.edgeWidth == doctest::Approx(0.35f));
        CHECK(cfg.vignetteStrength == doctest::Approx(1.0f));
        CHECK(cfg.vignetteWidth == doctest::Approx(0.35f));
        CHECK(cfg.tintRgb == 0x70AEE8u);
        CHECK(cfg.tintStrength == doctest::Approx(0.2f));
        CHECK(cfg.visionMode == ScopeVisionMode::Normal);
        CHECK(cfg.visionGain == doctest::Approx(3.0f));
        CHECK(cfg.visionNoise == doctest::Approx(0.025f));
        CHECK(cfg.hasOverlay());
    }

    {
        nlohmann::json raw = {
            {"scope_lens",
             {
                 {"distortion", 5.0},
                 {"aberration", -1.0},
                 {"edge_width", 4.0},
                 {"vignette_strength", 2.5},
                 {"vignette_width", 0.0},
                 {"tint", "#1F2A3B"},
                 {"tint_strength", 0.5},
                 {"vision_mode", "NIGHT_VISION_GREEN"},
                 {"vision_gain", 99.0},
                 {"vision_noise", -0.5},
             }}
        };
        auto const cfg = parseScopeLensConfig(raw);
        CHECK(cfg.distortion == doctest::Approx(0.2f));
        CHECK(cfg.aberration == doctest::Approx(0.0f));
        CHECK(cfg.edgeWidth == doctest::Approx(2.0f));
        CHECK(cfg.vignetteStrength == doctest::Approx(1.0f));
        CHECK(cfg.vignetteWidth == doctest::Approx(0.0f));
        CHECK(cfg.tintRgb == 0x1F2A3Bu);
        CHECK(cfg.tintStrength == doctest::Approx(0.5f));
        CHECK(cfg.visionMode == ScopeVisionMode::NightVisionGreen);
        CHECK(cfg.visionGain == doctest::Approx(12.0f));
        CHECK(cfg.visionNoise == doctest::Approx(0.0f));
    }

    {
        nlohmann::json raw = {
            {"scope_lens",
             {
                 {"tint", "bad-hex"},
                 {"distortion", 0.0},
                 {"aberration", 0.0},
                 {"vignette_strength", 0.0},
                 {"tint_strength", 0.0},
                 {"vision_mode", "THERMAL_IRONBOW"},
             }}
        };
        auto const cfg = parseScopeLensConfig(raw);
        CHECK(cfg.tintRgb == 0xFFFFFFu);
        CHECK(cfg.visionMode == ScopeVisionMode::ThermalIronbow);
        CHECK(isThermalVisionMode(cfg.visionMode));
        CHECK_FALSE(cfg.hasEdgeEffects());
        CHECK(cfg.hasOverlay()); // non-Normal visionMode still triggers optical lens pass
    }

    {
        ScopeLensConfig cfg;
        cfg.vignetteStrength = 0.0f;
        cfg.tintStrength     = 0.0f;
        CHECK(cfg.hasEdgeEffects()); // default distortion=0.05, aberration=0.007, edgeWidth=0.35
        CHECK(cfg.hasOverlay());
        cfg.edgeWidth = 0.0f;
        CHECK_FALSE(cfg.hasEdgeEffects());
        CHECK_FALSE(cfg.hasOverlay());
    }

    CHECK(parseVisionMode("NIGHT_VISION_WHITE") == ScopeVisionMode::NightVisionWhite);
    CHECK(parseVisionMode("THERMAL_WHITE_HOT") == ScopeVisionMode::ThermalWhiteHot);
    CHECK(parseVisionMode("THERMAL_BLACK_HOT") == ScopeVisionMode::ThermalBlackHot);
    CHECK(parseVisionMode("UNKNOWN_MODE") == ScopeVisionMode::Normal);
}

TEST_CASE("buildScopeLensSlot builds circular and rectangular soft vignette + coating lens textures") {
    std::vector<Vertex> const ocularQuad = {
        Vertex{{-0.5f, -0.5f, 0.25f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
        Vertex{{0.5f, -0.5f, 0.25f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
        Vertex{{0.5f, 0.5f, 0.25f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
        Vertex{{-0.5f, 0.5f, 0.25f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
    };
    glm::vec3 const eyePos{0.f, 0.f, 2.f};

    SUBCASE("Circular alpha-masked ocular produces clear exterior, dark rim, smooth blue tint center") {
        constexpr int        W = 64, H = 64;
        std::vector<uint8_t> png(W * H * 4, 0);
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                float const dx = (static_cast<float>(x) + 0.5f) - 32.0f;
                float const dy = (static_cast<float>(y) + 0.5f) - 32.0f;
                if (dx * dx + dy * dy <= 24.0f * 24.0f) {
                    size_t const idx = (static_cast<size_t>(y) * W + x) * 4;
                    png[idx + 0]     = 255;
                    png[idx + 1]     = 255;
                    png[idx + 2]     = 255;
                    png[idx + 3]     = 255;
                }
            }
        }
        ScopeLensConfig cfg; // defaults: #70AEE8, tintStrength=0.2, vignetteStrength=1.0, vignetteWidth=0.35
        auto const      slot = buildScopeLensSlot(ocularQuad, eyePos, png, W, H, cfg, 128);
        REQUIRE(slot.valid());
        CHECK(slot.size == 128);
        CHECK(slot.quad[0].normal.z > 0.99f);

        auto px = [&](int x, int y) {
            size_t const i = (static_cast<size_t>(y) * slot.size + x) * 4;
            return std::array<uint8_t, 4>{slot.rgba[i], slot.rgba[i + 1], slot.rgba[i + 2], slot.rgba[i + 3]};
        };

        // Corner outside circular alpha mask is multiplicative identity (255,255,255,255).
        auto const corner = px(4, 4);
        CHECK(corner[0] == 255);
        CHECK(corner[1] == 255);
        CHECK(corner[2] == 255);
        CHECK(corner[3] == 255);

        // Rim just inside circle radius (center = 64,64; circle radius in 124 inner = 24/64 * 124 = 46.5).
        auto const rim = px(64 + 44, 64);
        CHECK(rim[0] <= 80);
        CHECK(rim[1] <= 80);
        CHECK(rim[2] <= 80);
        CHECK(rim[3] == 255);

        // Center pixel matches Java LensTint = 1 + (tint - 1) * 0.2 for #70AEE8 -> ~(226, 239, 250).
        auto const center = px(64, 64);
        CHECK(center[0] >= 220);
        CHECK(center[0] <= 232);
        CHECK(center[1] >= 233);
        CHECK(center[1] <= 245);
        CHECK(center[2] >= 244);
        CHECK(center[2] <= 255);
        CHECK(center[2] > center[1]);
        CHECK(center[1] > center[0]);
        CHECK(center[3] == 255);

        // Output UV bounds match [0, 1].
        for (auto const& v : slot.quad) {
            CHECK(v.uv.x >= 0.f);
            CHECK(v.uv.x <= 1.f);
            CHECK(v.uv.y >= 0.f);
            CHECK(v.uv.y <= 1.f);
        }
    }

    SUBCASE("Solid rectangular ocular has padding border, dark inner edge, clear center when tintStrength=0") {
        std::vector<uint8_t> const solidPng(16 * 16 * 4, 255);
        ScopeLensConfig            cfg;
        cfg.tintStrength     = 0.0f;
        cfg.vignetteStrength = 1.0f;
        cfg.vignetteWidth    = 0.35f;

        auto const slot = buildScopeLensSlot(ocularQuad, eyePos, solidPng, 16, 16, cfg, 128);
        REQUIRE(slot.valid());
        auto px = [&](int x, int y) {
            size_t const i = (static_cast<size_t>(y) * slot.size + x) * 4;
            return std::array<uint8_t, 4>{slot.rgba[i], slot.rgba[i + 1], slot.rgba[i + 2], slot.rgba[i + 3]};
        };

        CHECK(px(0, 64) == std::array<uint8_t, 4>{255, 255, 255, 255}); // outer 2-texel padding is identity
        CHECK(px(2, 64)[0] <= 105);                                      // edge right inside quad has strong vignette
        CHECK(px(2, 64)[3] == 255);
        CHECK(px(64, 64)[0] >= 250);                                     // center has near-zero vignette and zero tint
        CHECK(px(64, 64)[3] == 255);
    }

    SUBCASE("Night vision green mode tints interior green") {
        std::vector<uint8_t> const solidPng(8 * 8 * 4, 255);
        ScopeLensConfig            cfg;
        cfg.visionMode = ScopeVisionMode::NightVisionGreen;

        auto const slot = buildScopeLensSlot(ocularQuad, eyePos, solidPng, 8, 8, cfg, 64);
        REQUIRE(slot.valid());
        size_t const ci = (32u * 64u + 32u) * 4u;
        CHECK(slot.rgba[ci + 1] > slot.rgba[ci + 0]);
        CHECK(slot.rgba[ci + 1] > slot.rgba[ci + 2]);
        CHECK(slot.rgba[ci + 3] == 255);
    }

    SUBCASE("Zero-effect config produces empty slot data") {
        std::vector<uint8_t> const solidPng(8 * 8 * 4, 255);
        ScopeLensConfig            cfg;
        cfg.distortion       = 0.0f;
        cfg.aberration       = 0.0f;
        cfg.vignetteStrength = 0.0f;
        cfg.tintStrength     = 0.0f;
        cfg.visionMode       = ScopeVisionMode::Normal;
        auto const slot      = buildScopeLensSlot(ocularQuad, eyePos, solidPng, 8, 8, cfg, 64);
        CHECK_FALSE(slot.valid());
    }

    SUBCASE("Part::Ring in front of ocular punches out occluded rim so vignette hugs visible aperture") {
        std::vector<uint8_t> const solidPng(8 * 8 * 4, 255);
        std::vector<Vertex>        ringQuads;
        auto addQuad = [&](float x0, float y0, float x1, float y1, float z) {
            ringQuads.push_back(Vertex{{x0, y0, z}, {0.f, 0.f}, {0.f, 0.f, 1.f}});
            ringQuads.push_back(Vertex{{x1, y0, z}, {1.f, 0.f}, {0.f, 0.f, 1.f}});
            ringQuads.push_back(Vertex{{x1, y1, z}, {1.f, 1.f}, {0.f, 0.f, 1.f}});
            ringQuads.push_back(Vertex{{x0, y1, z}, {0.f, 1.f}, {0.f, 0.f, 1.f}});
        };
        // 4 bars leaving a [-0.30, +0.30] opening in front of the [-0.50, +0.50] ocular quad.
        addQuad(-0.6f, 0.30f, 0.6f, 0.6f, 0.25f);
        addQuad(-0.6f, -0.6f, 0.6f, -0.30f, 0.25f);
        addQuad(-0.6f, -0.30f, -0.30f, 0.30f, 0.25f);
        addQuad(0.30f, -0.30f, 0.6f, 0.30f, 0.25f);

        ScopeLensConfig cfg; // defaults: #70AEE8, vignetteStrength=1, vignetteWidth=0.35
        auto const      slot = buildScopeLensSlot(ocularQuad, eyePos, solidPng, 8, 8, cfg, 128, ringQuads);
        REQUIRE(slot.valid());
        auto px = [&](int x, int y) {
            size_t const i = (static_cast<size_t>(y) * slot.size + x) * 4;
            return std::array<uint8_t, 4>{slot.rgba[i], slot.rgba[i + 1], slot.rgba[i + 2], slot.rgba[i + 3]};
        };

        // [-0.5, +0.5] maps to [2, 126]; 0.30 maps to 64 +/- 37.2 -> ~27..101.
        // Collar pixels inside ocular_scope behind the ring frame (x=12, y=64 and x=64, y=12)
        // are sealed with solid black vignette (0,0,0,255) so sway/parallax never leaks sky.
        CHECK(px(12, 64)[0] <= 5);
        CHECK(px(12, 64)[1] <= 5);
        CHECK(px(12, 64)[2] <= 5);
        CHECK(px(12, 64)[3] == 255);
        CHECK(px(64, 12)[0] <= 5);
        CHECK(px(64, 12)[2] <= 5);
        CHECK(px(64, 12)[3] == 255);

        // Outer padding strictly outside ocular_scope stays multiplicative identity (255,255,255,255).
        CHECK(px(0, 64) == std::array<uint8_t, 4>{255, 255, 255, 255});
        CHECK(px(64, 0) == std::array<uint8_t, 4>{255, 255, 255, 255});

        // Just inside the visible ring aperture (~27, 64) has strong dark vignette.
        auto const rim = px(27, 64);
        CHECK(rim[0] <= 80);
        CHECK(rim[3] == 255);
        CHECK(px(29, 64)[0] <= 110);

        // Center (64, 64) retains smooth Java-exact blue multiplicative tint ~(226, 239, 250).
        auto const center = px(64, 64);
        CHECK(center[0] >= 220);
        CHECK(center[0] <= 232);
        CHECK(center[2] >= 244);
        CHECK(center[2] > center[0]);
        CHECK(center[3] == 255);

        // Ring geometry strictly behind nPlane (z < 0.25 - 0.05) is clipped away by n >= nPlane
        // half-space and does NOT punch out the aperture.
        std::vector<Vertex> const behindRing = {
            Vertex{{-0.4f, -0.4f, 0.15f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.4f, -0.4f, 0.15f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.4f, 0.4f, 0.15f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
            Vertex{{-0.4f, 0.4f, 0.15f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
        };
        auto const behindSlot = buildScopeLensSlot(ocularQuad, eyePos, solidPng, 8, 8, cfg, 64, behindRing);
        REQUIRE(behindSlot.valid());
        size_t const behindCenter = (32u * 64u + 32u) * 4u;
        CHECK(behindSlot.rgba[behindCenter + 0] >= 220);
        CHECK(behindSlot.rgba[behindCenter + 2] >= 244);
        CHECK(behindSlot.rgba[behindCenter + 3] == 255);

        // Safety fallback: if a ring covers 100% of the ocular, keep unpunched ocular mask.
        std::vector<Vertex> const fullCoverRing = {
            Vertex{{-1.f, -1.f, 0.25f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{1.f, -1.f, 0.25f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{1.f, 1.f, 0.25f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
            Vertex{{-1.f, 1.f, 0.25f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
        };
        auto const fallbackSlot = buildScopeLensSlot(ocularQuad, eyePos, solidPng, 8, 8, cfg, 64, fullCoverRing);
        REQUIRE(fallbackSlot.valid());
        CHECK(fallbackSlot.rgba[(32u * 64u + 32u) * 4u + 0] >= 220);
        CHECK(fallbackSlot.rgba[(32u * 64u + 32u) * 4u + 2] >= 244);
        CHECK(fallbackSlot.rgba[(32u * 64u + 32u) * 4u + 3] == 255);
    }

    SUBCASE("StraightAlpha mode produces transparent exterior, solid black collar behind ring, and subtle optical tint center") {
        std::vector<uint8_t> const solidPng(8 * 8 * 4, 255);
        std::vector<Vertex>        ringQuads;
        auto addQuad = [&](float x0, float y0, float x1, float y1, float z) {
            ringQuads.push_back(Vertex{{x0, y0, z}, {0.f, 0.f}, {0.f, 0.f, 1.f}});
            ringQuads.push_back(Vertex{{x1, y0, z}, {1.f, 0.f}, {0.f, 0.f, 1.f}});
            ringQuads.push_back(Vertex{{x1, y1, z}, {1.f, 1.f}, {0.f, 0.f, 1.f}});
            ringQuads.push_back(Vertex{{x0, y1, z}, {0.f, 1.f}, {0.f, 0.f, 1.f}});
        };
        addQuad(-0.6f, 0.30f, 0.6f, 0.6f, 0.25f);
        addQuad(-0.6f, -0.6f, 0.6f, -0.30f, 0.25f);
        addQuad(-0.6f, -0.30f, -0.30f, 0.30f, 0.25f);
        addQuad(0.30f, -0.30f, 0.6f, 0.30f, 0.25f);

        ScopeLensConfig cfg; // defaults: #70AEE8, tintStrength=0.2, vignetteStrength=1, vignetteWidth=0.35
        auto const slot = buildScopeLensSlot(
            ocularQuad, eyePos, solidPng, 8, 8, cfg, 128, ringQuads, ScopeLensBlendMode::StraightAlpha
        );
        REQUIRE(slot.valid());
        auto px = [&](int x, int y) {
            size_t const i = (static_cast<size_t>(y) * slot.size + x) * 4;
            return std::array<uint8_t, 4>{slot.rgba[i], slot.rgba[i + 1], slot.rgba[i + 2], slot.rgba[i + 3]};
        };

        // Outer padding is transparent black (0,0,0,0).
        CHECK(px(0, 64) == std::array<uint8_t, 4>{0, 0, 0, 0});
        CHECK(px(64, 0) == std::array<uint8_t, 4>{0, 0, 0, 0});

        // Collar behind ring is solid opaque black (0,0,0,255).
        CHECK(px(12, 64) == std::array<uint8_t, 4>{0, 0, 0, 255});
        CHECK(px(64, 12) == std::array<uint8_t, 4>{0, 0, 0, 255});

        // Rim just inside visible aperture has strong vignette alpha and very dark RGB.
        auto const rim = px(27, 64);
        CHECK(rim[3] >= 180);
        CHECK(rim[0] <= 12);
        CHECK(rim[2] <= 18);

        // Center retains subtle cool tint (B > G > R) with low alpha ~5.6/255 (3..10).
        auto const center = px(64, 64);
        CHECK(center[3] >= 3);
        CHECK(center[3] <= 10);
        CHECK(center[2] > center[1]);
        CHECK(center[1] > center[0]);

        // Night vision green straight-alpha mode produces green-dominant center.
        ScopeLensConfig nvCfg = cfg;
        nvCfg.visionMode      = ScopeVisionMode::NightVisionGreen;
        auto const nvSlot = buildScopeLensSlot(
            ocularQuad, eyePos, solidPng, 8, 8, nvCfg, 64, {}, ScopeLensBlendMode::StraightAlpha
        );
        REQUIRE(nvSlot.valid());
        size_t const ci = (32u * 64u + 32u) * 4u;
        CHECK(nvSlot.rgba[ci + 1] > nvSlot.rgba[ci + 0]);
        CHECK(nvSlot.rgba[ci + 1] > nvSlot.rgba[ci + 2]);
        CHECK(nvSlot.rgba[ci + 3] >= 50);
    }
}

TEST_CASE("ScopeLensPass packs clip triangles, manages keyed frame ring, and exports HLSL entrypoints") {
    SUBCASE("packScopeLensClipTriangles splits quads, keeps repeated-vertex tris once, and rejects behind-camera w<=0") {
        glm::mat4 const clipFromScope = glm::perspective(glm::radians(90.f), 1.0f, 0.1f, 100.f);
        std::vector<Vertex> quads = {
            // Non-degenerate quad at z = -1 -> 2 triangles (6 verts)
            Vertex{{-0.5f, -0.5f, -1.0f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.5f, -0.5f, -1.0f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.5f, 0.5f, -1.0f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
            Vertex{{-0.5f, 0.5f, -1.0f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
            // Clipped single triangle repeated on v3 == v2 -> 1 triangle (3 verts)
            Vertex{{0.0f, 0.0f, -2.0f}, {0.2f, 0.3f}, {0.f, 0.f, 1.f}},
            Vertex{{0.5f, 0.0f, -2.0f}, {0.7f, 0.3f}, {0.f, 0.f, 1.f}},
            Vertex{{0.25f, 0.5f, -2.0f}, {0.45f, 0.8f}, {0.f, 0.f, 1.f}},
            Vertex{{0.25f, 0.5f, -2.0f}, {0.45f, 0.8f}, {0.f, 0.f, 1.f}},
            // Behind camera (z = +1 -> w = -1 <= 0) -> rejected (0 verts)
            Vertex{{-0.5f, -0.5f, 1.0f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.5f, -0.5f, 1.0f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.5f, 0.5f, 1.0f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
            Vertex{{-0.5f, 0.5f, 1.0f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
        };

        std::vector<ScopeLensClipVertex> packed;
        packScopeLensClipTriangles(quads, clipFromScope, packed);
        REQUIRE(packed.size() == 9);
        CHECK(packed[0].clipPos[3] == doctest::Approx(1.0f));
        CHECK(packed[0].clipPos[0] == doctest::Approx(-0.5f));
        CHECK(packed[0].clipPos[1] == doctest::Approx(-0.5f));
        CHECK(packed[0].uv[0] == doctest::Approx(0.f));
        CHECK(packed[0].uv[1] == doctest::Approx(0.f));
        CHECK(packed[8].clipPos[3] == doctest::Approx(2.0f));
        CHECK(packed[8].uv[0] == doctest::Approx(0.45f));
        CHECK(packed[8].uv[1] == doctest::Approx(0.8f));
    }

    SUBCASE("ScopeLensFrameRing handles exact hits, latest fallback, and empty non-ADS consumption") {
        ScopeLensFrameRing<int> ring;
        int f0 = 0, f1 = 0, f2 = 0;
        bool exact = false;

        ring.publish(&f0, 101);
        ring.publish(&f1, 202);
        ring.publish(&f0, 109); // overwrite same key

        CHECK(ring.consume(&f2) == std::nullopt);
        auto c0 = ring.consumeExactOrLatest(&f0, exact);
        REQUIRE(c0.has_value());
        CHECK(exact);
        CHECK(*c0 == 109);

        // Mismatched key (&f2) falls back to latest remaining frame (f1=202) and drains ring once.
        auto fb = ring.consumeExactOrLatest(&f2, exact);
        REQUIRE(fb.has_value());
        CHECK_FALSE(exact);
        CHECK(*fb == 202);
        CHECK(ring.consumeExactOrLatest(&f1, exact) == std::nullopt);
        CHECK(ring.consumeExactOrLatest(&f0, exact) == std::nullopt);

        ring.publish(&f0, 303);
        ring.clear();
        CHECK(ring.consumeExactOrLatest(&f0, exact) == std::nullopt);
    }

    SUBCASE("selectScopeViewEyePos aligns with nearest XY optical axis regardless of scope_view numbering") {
        glm::vec3 const ocularCenter{0.0f, 1.90646f, 2.85072f};
        std::vector<glm::vec3> const views = {
            {0.0f, 1.90646f, 9.85072f}, // scope_view aligned with main ocular
            {0.0f, 4.12474f, 8.0f},     // top backup red-dot sight view
        };
        auto const picked = selectScopeViewEyePos(ocularCenter, views, views[1]);
        CHECK(picked.y == doctest::Approx(1.90646f));
        CHECK(picked.z == doctest::Approx(9.85072f));
    }

    SUBCASE("Part::Ring punching extracts convex ringAperturePoly inside ring opening on nInnerLip plane") {
        std::vector<uint8_t> const solidPng(8 * 8 * 4, 255);
        std::vector<Vertex> const  ocularQuad = {
            Vertex{{-0.5f, -0.5f, 0.0f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.5f, -0.5f, 0.0f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.5f, 0.5f, 0.0f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
            Vertex{{-0.5f, 0.5f, 0.0f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
        };
        std::vector<Vertex> ringQuads;
        auto addQuad = [&](float x0, float y0, float x1, float y1, float z) {
            ringQuads.push_back(Vertex{{x0, y0, z}, {0.f, 0.f}, {0.f, 0.f, 1.f}});
            ringQuads.push_back(Vertex{{x1, y0, z}, {1.f, 0.f}, {0.f, 0.f, 1.f}});
            ringQuads.push_back(Vertex{{x1, y1, z}, {1.f, 1.f}, {0.f, 0.f, 1.f}});
            ringQuads.push_back(Vertex{{x0, y1, z}, {0.f, 1.f}, {0.f, 0.f, 1.f}});
        };
        addQuad(-0.6f, 0.30f, 0.6f, 0.6f, 0.25f);
        addQuad(-0.6f, -0.6f, 0.6f, -0.30f, 0.25f);
        addQuad(-0.6f, -0.30f, -0.30f, 0.30f, 0.25f);
        addQuad(0.30f, -0.30f, 0.6f, 0.30f, 0.25f);

        ScopeLensConfig cfg;
        auto const      slot = buildScopeLensSlot(ocularQuad, {0.f, 0.f, 10.f}, solidPng, 8, 8, cfg, 128, ringQuads);
        REQUIRE(slot.valid());
        REQUIRE(slot.ringAperturePoly.size() >= 3);
        REQUIRE(slot.ringAperturePoly.size() <= 24);
        for (auto const& p : slot.ringAperturePoly) {
            CHECK(p.z == doctest::Approx(0.25f).epsilon(0.02f));
            CHECK(std::abs(p.x) <= 0.33f);
            CHECK(std::abs(p.y) <= 0.33f);
        }
    }

    SUBCASE("ScopeLensFrameNumberRing pairs exact frame numbers, rekeys, and never wipes newer frames on miss") {
        ScopeLensFrameNumberRing<int, 8> ring;
        ring.publish(10, 9, 100);
        ring.publish(11, 10, 110);
        ring.publish(12, 11, 120);

        // Consuming an older or missing frame (8) never wipes newer in-flight frames (10, 11, 12).
        CHECK(ring.consumeExact(8) == std::nullopt);
        CHECK(ring.size() == 3);

        // Exact match consumes matching frame (11) and prunes strictly older (10), leaving newer (12).
        auto hit = ring.consumeExact(11);
        REQUIRE(hit.has_value());
        CHECK(*hit == 110);
        CHECK(ring.size() == 1);
        CHECK(ring.consumeExact(10) == std::nullopt);

        // singleUnconsumedPredRet succeeds only when exactly 1 slot with predRet > 0 is present.
        uint32_t pred = 0;
        CHECK(ring.singleUnconsumedPredRet(pred));
        CHECK(pred == 11);

        // rekey updates the unconsumed frame number cleanly.
        ring.rekey(12, 13);
        CHECK(ring.consumeExact(12) == std::nullopt);
        auto rekeyHit = ring.consumeExact(13);
        REQUIRE(rekeyHit.has_value());
        CHECK(*rekeyHit == 120);
        CHECK(ring.size() == 0);
    }

    SUBCASE("Embedded HLSL shader exposes VSMain, PSMain, PSOpticalLens, PSReticle, and Scene/Aux bindings") {
        std::string_view hlsl(kScopeLensHlsl);
        CHECK(hlsl.find("VSMain") != std::string_view::npos);
        CHECK(hlsl.find("VSMainDepth") != std::string_view::npos);
        CHECK(hlsl.find("PSMain") != std::string_view::npos);
        CHECK(hlsl.find("PSOpticalLens") != std::string_view::npos);
        CHECK(hlsl.find("PSReticle") != std::string_view::npos);
        CHECK(hlsl.find("PSAlphaCutoutDepth") != std::string_view::npos);
        CHECK(hlsl.find("PSMaskNoop") != std::string_view::npos);
        CHECK(hlsl.find("gSceneTex") != std::string_view::npos);
        CHECK(hlsl.find("gAuxTex") != std::string_view::npos);
        CHECK(hlsl.find("gPointSampler") != std::string_view::npos);
    }

    SUBCASE("buildScopeLensSlot emits normalized 16-bit EDT distance map (distR16) for Stage 2 shader") {
        std::vector<uint8_t> const solidPng(16 * 16 * 4, 255);
        std::vector<Vertex> const  quad = {
            Vertex{{-0.5f, -0.5f, 0.25f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.5f, -0.5f, 0.25f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.5f, 0.5f, 0.25f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
            Vertex{{-0.5f, 0.5f, 0.25f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
        };
        ScopeLensConfig cfg;
        auto const      slot = buildScopeLensSlot(quad, {0.f, 0.f, 2.f}, solidPng, 16, 16, cfg, 128);
        REQUIRE(slot.valid());
        REQUIRE(slot.distR16.size() == 128u * 128u);

        // Outer padding is 0; rim just inside aperture has low distance; center has normDist ~ 1.0 (distR16 ~ 32768).
        uint16_t const outer  = slot.distR16[64u * 128u + 0u];
        uint16_t const rim    = slot.distR16[64u * 128u + 6u];
        uint16_t const center = slot.distR16[64u * 128u + 64u];
        CHECK(outer == 0);
        CHECK(rim > outer);
        CHECK(center > rim);
        float const centerNormDist = (static_cast<float>(center) / 65535.0f) * 2.0f;
        CHECK(centerNormDist == doctest::Approx(1.0f).epsilon(0.05f));
    }

    SUBCASE("computeLensScreenBounds maps NDC (+x, +y) to top-left screen UVs and rejects behind-camera quads") {
        glm::mat4 const clipFromScope = glm::perspective(glm::radians(90.f), 1.0f, 0.1f, 100.f);
        // Asymmetric quad in top-right quadrant (+x, +y) at z = -1 -> D3D12 u > 0.5, v < 0.5
        std::vector<Vertex> const frontQuad = {
            Vertex{{0.2f, 0.2f, -1.0f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.6f, 0.2f, -1.0f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.6f, 0.6f, -1.0f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.2f, 0.6f, -1.0f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
        };
        auto const b = computeLensScreenBounds(frontQuad, clipFromScope);
        REQUIRE(b.valid);
        CHECK(b.centerU == doctest::Approx(0.7f).epsilon(1e-3f)); // 0.5 + 0.4 * 0.5 = 0.7
        CHECK(b.centerV == doctest::Approx(0.3f).epsilon(1e-3f)); // 0.5 - 0.4 * 0.5 = 0.3
        CHECK(b.radiusU == doctest::Approx(0.1f).epsilon(1e-3f));
        CHECK(b.radiusV == doctest::Approx(0.1f).epsilon(1e-3f));

        std::vector<Vertex> const behindQuad = {
            Vertex{{-0.5f, -0.5f, 1.0f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.5f, -0.5f, 1.0f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.5f, 0.5f, 1.0f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
            Vertex{{-0.5f, 0.5f, 1.0f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
        };
        CHECK_FALSE(computeLensScreenBounds(behindQuad, clipFromScope).valid);
    }

    SUBCASE("packScopeLensRawClipTriangles keeps near-straddling triangles for GPU clip while dropping all-behind triangles") {
        glm::mat4 const clipFromBone = glm::perspective(glm::radians(90.f), 1.0f, 0.5f, 10.0f);

        // One edge straddles near plane (w <= 0 at z = +0.5f, in front at z = -1.5f).
        std::vector<Vertex> const straddlingQuad = {
            Vertex{{-0.2f, -0.2f, -1.5f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.2f, -0.2f, -1.5f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.2f, 0.2f, 0.5f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
            Vertex{{-0.2f, 0.2f, 0.5f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
        };
        std::vector<ScopeLensClipVertex> verts;
        packScopeLensRawClipTriangles(straddlingQuad, clipFromBone, verts);
        CHECK(verts.size() == 6);

        // Quad between near (0.5) and 2*near (1.0) in OpenGL clip space (-w < z < 0, w > 0) is preserved.
        std::vector<Vertex> const nearZoneQuad = {
            Vertex{{-0.2f, -0.2f, -0.75f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{ 0.2f, -0.2f, -0.75f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{ 0.2f,  0.2f, -0.75f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
            Vertex{{-0.2f,  0.2f, -0.75f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
        };
        verts.clear();
        packScopeLensRawClipTriangles(nearZoneQuad, clipFromBone, verts);
        REQUIRE(verts.size() == 6);
        CHECK(verts[0].clipPos[2] < 0.0f);
        CHECK(verts[0].clipPos[2] > -verts[0].clipPos[3]);

        // Entire quad behind camera (z = +1.0f -> w < 0) is rejected cleanly.
        std::vector<Vertex> const behindQuad = {
            Vertex{{-0.2f, -0.2f, 1.0f}, {0.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.2f, -0.2f, 1.0f}, {1.f, 0.f}, {0.f, 0.f, 1.f}},
            Vertex{{0.2f, 0.2f, 1.0f}, {1.f, 1.f}, {0.f, 0.f, 1.f}},
            Vertex{{-0.2f, 0.2f, 1.0f}, {0.f, 1.f}, {0.f, 0.f, 1.f}},
        };
        verts.clear();
        packScopeLensRawClipTriangles(behindQuad, clipFromBone, verts);
        CHECK(verts.empty());

        // Non-finite vertex causes rejection.
        std::vector<Vertex> badQuad = straddlingQuad;
        badQuad[0].pos.x            = std::numeric_limits<float>::quiet_NaN();
        verts.clear();
        packScopeLensRawClipTriangles(badQuad, clipFromBone, verts);
        CHECK(verts.size() == 0);
    }

    SUBCASE("isThermalHeatSource matches Java ThermalImagingHelper defaults") {
        CHECK(isThermalHeatSource("minecraft:zombie", true));
        CHECK(isThermalHeatSource("minecraft:player", true));
        CHECK_FALSE(isThermalHeatSource("minecraft:armor_stand", true));
        CHECK_FALSE(isThermalHeatSource("minecraft:minecart", false));
        CHECK_FALSE(isThermalHeatSource("tacz:target_minecart", false));
        CHECK_FALSE(isThermalHeatSource("minecraft:item", false));
    }

    SUBCASE("packHudQuadClipTriangles converts GUI coords to D3D12 NDC and rejects invalid bounds") {
        std::vector<ScopeLensClipVertex> verts;
        // Center 16x16 quad on a 400x200 GUI canvas -> x=[192..208] -> NDC[-0.04..0.04], y=[92..108] -> NDC[0.08..-0.08]
        packHudQuadClipTriangles(192.f, 92.f, 16.f, 16.f, 0.25f, 0.5f, 0.5f, 0.5f, 400.f, 200.f, verts);
        REQUIRE(verts.size() == 6);
        // TL
        CHECK(verts[0].clipPos[0] == doctest::Approx(-0.04f).epsilon(1e-4f));
        CHECK(verts[0].clipPos[1] == doctest::Approx(0.08f).epsilon(1e-4f));
        CHECK(verts[0].uv[0] == doctest::Approx(0.25f));
        CHECK(verts[0].uv[1] == doctest::Approx(0.5f));
        // BR (shared verts[2])
        CHECK(verts[2].clipPos[0] == doctest::Approx(0.04f).epsilon(1e-4f));
        CHECK(verts[2].clipPos[1] == doctest::Approx(-0.08f).epsilon(1e-4f));
        CHECK(verts[2].uv[0] == doctest::Approx(0.75f));
        CHECK(verts[2].uv[1] == doctest::Approx(1.0f));

        // Zero size / invalid screen rejected cleanly.
        packHudQuadClipTriangles(0.f, 0.f, 0.f, 10.f, 0.f, 0.f, 1.f, 1.f, 400.f, 200.f, verts);
        packHudQuadClipTriangles(0.f, 0.f, 10.f, 10.f, 0.f, 0.f, 1.f, 1.f, 0.f, 200.f, verts);
        CHECK(verts.size() == 6);
    }

    SUBCASE("packHudAsciiTextClipTriangles emits 6 verts per visible char and strips color codes") {
        std::vector<ScopeLensClipVertex> verts;
        // "§aA §r!" has 2 visible glyphs ('A', '!') + 1 space; color codes produce 0 verts.
        packHudAsciiTextClipTriangles("\xC2\xA7" "aA \xC2\xA7" "r!", 100.f, 50.f, 1.0f, 400.f, 200.f, verts);
        CHECK(verts.size() == 12);
        CHECK(verts[6].clipPos[0] > verts[0].clipPos[0]);
    }

    SUBCASE("packThermalSkinnedTriangles transforms bones, handles indexed/quad/tri meshes, culls frustum, and caps") {
        glm::mat4 const clipFromActor = glm::perspective(glm::radians(90.f), 1.0f, 0.5f, 50.0f);
        std::vector<glm::vec3> const pos = {
            {-0.5f, -0.5f, -2.0f},
            { 0.5f, -0.5f, -2.0f},
            { 0.5f,  0.5f, -2.0f},
            {-0.5f,  0.5f, -2.0f},
        };
        std::vector<uint16_t> const boneIds = {0, 0, 1, 1};
        std::vector<glm::mat4> const bones = {
            glm::mat4(1.0f),
            glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f)),
        };

        std::vector<ScopeLensClipVertex> out;
        // Non-indexed QuadList with bone skinning enabled -> 6 verts, vertices 2 & 3 shifted +1 in Y.
        packThermalSkinnedTriangles(pos, boneIds, {}, true, true, bones, clipFromActor, out, 64);
        REQUIRE(out.size() == 6);
        CHECK(out[2].clipPos[1] == doctest::Approx(1.5f).epsilon(1e-3f)); // 0.5 + 1.0

        // Indexed TriangleList (1 tri) with maxVerts cap
        std::vector<uint32_t> const idx = {0, 1, 2, 0, 2, 3};
        out.clear();
        packThermalSkinnedTriangles(pos, {}, idx, false, false, {}, clipFromActor, out, 3);
        CHECK(out.size() == 3);

        // Offscreen frustum cull (+100 X at z=-2)
        std::vector<glm::vec3> const offscreen = {
            {100.f, -0.5f, -2.f},
            {101.f, -0.5f, -2.f},
            {101.f,  0.5f, -2.f},
        };
        out.clear();
        packThermalSkinnedTriangles(offscreen, {}, {}, false, false, {}, clipFromActor, out, 64);
        CHECK(out.empty());

        // Zero-scale bone matrix (hidden ModelPart) with non-zero translation is skipped
        std::vector<uint16_t> const zeroBoneIds = {0, 0, 0};
        glm::mat4 const zeroScaleMat = glm::translate(glm::mat4(0.0f), glm::vec3(0.f, 0.f, 0.f))
                                     + glm::mat4(0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,-2.f,1.f);
        std::vector<glm::vec3> const localTri = {
            {-0.2f, -0.2f, 0.f},
            { 0.2f, -0.2f, 0.f},
            { 0.2f,  0.2f, 0.f},
        };
        out.clear();
        packThermalSkinnedTriangles(localTri, zeroBoneIds, {}, false, true, std::vector<glm::mat4>{zeroScaleMat}, clipFromActor, out, 64);
        CHECK(out.empty());

        // Negative clip.z with positive clip.w inside [-w, w] X/Y is preserved (DepthClipEnable=FALSE)
        glm::mat4 const negZClip = glm::translate(glm::mat4(1.0f), glm::vec3(0.f, 0.f, -0.5f));
        std::vector<glm::vec3> const negZTri = {
            {-0.2f, -0.2f, 0.f},
            { 0.2f, -0.2f, 0.f},
            { 0.2f,  0.2f, 0.f},
        };
        out.clear();
        packThermalSkinnedTriangles(negZTri, {}, {}, false, false, {}, negZClip, out, 64);
        REQUIRE(out.size() == 3);
        CHECK(out[0].clipPos[2] < 0.0f);
        CHECK(out[0].clipPos[3] > 0.0f);

        // Partial inactive-bone triangle (any vertex on zero-scale bone) is skipped and UVs are forwarded
        std::vector<glm::vec2> const triUvs = {
            {0.1f, 0.2f},
            {0.3f, 0.4f},
            {0.5f, 0.6f},
        };
        std::vector<uint16_t> const partialInactiveBones = {0, 0, 1};
        std::vector<glm::mat4> const mixedBones = {
            glm::translate(glm::mat4(1.0f), glm::vec3(0.f, 0.f, -2.f)),
            glm::mat4(0.0f),
        };
        out.clear();
        packThermalSkinnedTriangles(localTri, partialInactiveBones, {}, false, true, mixedBones, clipFromActor, out, 64, triUvs);
        CHECK(out.empty());

        std::vector<glm::mat4> const allActiveBones = {
            glm::translate(glm::mat4(1.0f), glm::vec3(0.f, 0.f, -2.f)),
            glm::translate(glm::mat4(1.0f), glm::vec3(0.f, 0.f, -2.f)),
        };
        out.clear();
        packThermalSkinnedTriangles(localTri, partialInactiveBones, {}, false, true, allActiveBones, clipFromActor, out, 64, triUvs);
        REQUIRE(out.size() == 3);
        CHECK(out[0].uv[0] == doctest::Approx(0.1f));
        CHECK(out[0].uv[1] == doctest::Approx(0.2f));
        CHECK(out[2].uv[0] == doctest::Approx(0.5f));
        CHECK(out[2].uv[1] == doctest::Approx(0.6f));
    }

    SUBCASE("Embedded HLSL shader exposes Stage 3 thermal mask and ironbow colormap") {
        std::string_view hlsl(kScopeLensHlsl);
        CHECK(hlsl.find("gThermalTex") != std::string_view::npos);
        CHECK(hlsl.find("gWorldDepthTex") != std::string_view::npos);
        CHECK(hlsl.find("gWorldDepthTexMS") != std::string_view::npos);
        CHECK(hlsl.find("VSMainThermal") != std::string_view::npos);
        CHECK(hlsl.find("0.5f * input.clipPos.z + 0.5f * input.clipPos.w") != std::string_view::npos);
        CHECK(hlsl.find("gP0.x * input.clipPos.w") != std::string_view::npos);
        CHECK(hlsl.find("max(0.25f, dEntity * 0.04f)") != std::string_view::npos);
        CHECK(hlsl.find("PSThermalWhite") != std::string_view::npos);
        CHECK(hlsl.find("PSThermalMask") != std::string_view::npos);
        CHECK(hlsl.find("PSThermalMaskMS") != std::string_view::npos);
        CHECK(hlsl.find("ironbow") != std::string_view::npos);
        CHECK(hlsl.find("visionMode == 3") != std::string_view::npos);
        CHECK(hlsl.find("visionMode == 4") != std::string_view::npos);
    }
}

TEST_CASE("Settings StringList formatting and trimming helpers behave predictably") {
    using namespace tacz::model::settings_ui;
    CHECK(trimListToken("  minecraft:glass \t\r\n") == "minecraft:glass");
    CHECK(trimListToken("   ") == "");
    CHECK(formatListSummary({}) == "空列表");
    CHECK(formatListSummary({"#forge:glass", "#forge:glass_panes"}) == "#forge:glass, #forge:glass_panes");
    CHECK(formatListSummary({"a", "b", "c", "d"}) == "a, b, c ... 等 4 项");
}

TEST_CASE("ScopeLens Unicode glyph helpers decode UTF-8, resolve prefix, scan bounds, and adjust ARKE depth") {
    using namespace tacz::model::scope;

    std::vector<uint32_t> cps;
    decodeUtf8Codepoints("[O] 交互", cps);
    REQUIRE(cps.size() == 6);
    CHECK(cps[0] == '[');
    CHECK(cps[1] == 'O');
    CHECK(cps[2] == ']');
    CHECK(cps[3] == ' ');
    CHECK(cps[4] == 0x4EA4u);
    CHECK(cps[5] == 0x4E92u);

    decodeUtf8Codepoints(std::string_view("A\x80\xFF\xE4\x01", 5), cps);
    REQUIRE(cps.size() >= 2);
    CHECK(cps[0] == 'A');

    CHECK(resolveUnicodeFontPrefix("") == "font/glyph_");
    CHECK(resolveUnicodeFontPrefix("font/glyph_") == "font/glyph_");
    CHECK(resolveUnicodeFontPrefix("font/glyph_00.png") == "font/glyph_");
    CHECK(resolveUnicodeFontPrefix("font/glyph_4E") == "font/glyph_");
    CHECK(resolveUnicodeFontPrefix("custom/glyph") == "custom/glyph_");

    // 256x256 sheet -> 16x16 cells
    std::vector<uint8_t> sheet(256u * 256u * 4u, 0u);
    auto setPx = [&](uint32_t cp, uint32_t lx, uint32_t ly) {
        uint32_t const idx = cp & 0xFFu;
        uint32_t const cx  = (idx & 15u) * 16u + lx;
        uint32_t const cy  = ((idx >> 4) & 15u) * 16u + ly;
        size_t const   off = (static_cast<size_t>(cy) * 256u + cx) * 4u;
        sheet[off + 0]     = 255;
        sheet[off + 1]     = 255;
        sheet[off + 2]     = 255;
        sheet[off + 3]     = 255;
    };
    setPx('O', 3, 2);
    setPx('O', 8, 12);
    setPx(0x4EA4u, 1, 1);
    setPx(0x4EA4u, 14, 14);

    auto const bO = scanUnicodeGlyphBounds(sheet.data(), 256, 256, 'O');
    CHECK(!bO.empty);
    CHECK(bO.xMin == 3);
    CHECK(bO.xMax == 8);
    float sx = 0.f, iw = 0.f, dw = 0.f, adv = 0.f;
    computeUnicodeGlyphMetrics(bO, 16u, 'O', sx, iw, dw, adv);
    CHECK(sx == doctest::Approx(3.0f));
    CHECK(iw == doctest::Approx(6.0f));
    CHECK(dw == doctest::Approx(3.0f));
    CHECK(adv == doctest::Approx(4.0f));

    auto const bCjk = scanUnicodeGlyphBounds(sheet.data(), 256, 256, 0x4EA4u);
    CHECK(!bCjk.empty);
    CHECK(bCjk.xMin == 1);
    CHECK(bCjk.xMax == 14);
    computeUnicodeGlyphMetrics(bCjk, 16u, 0x4EA4u, sx, iw, dw, adv);
    CHECK(iw == doctest::Approx(14.0f));
    CHECK(dw == doctest::Approx(7.0f));
    CHECK(adv == doctest::Approx(8.0f));

    auto const bEmpty = scanUnicodeGlyphBounds(sheet.data(), 256, 256, 'Z');
    CHECK(bEmpty.empty);
    computeUnicodeGlyphMetrics(bEmpty, 16u, 'Z', sx, iw, dw, adv);
    CHECK(dw == doctest::Approx(0.0f));
    CHECK(adv == doctest::Approx(4.0f));

    computeUnicodeGlyphMetrics({}, 16u, ' ', sx, iw, dw, adv);
    CHECK(adv == doctest::Approx(4.0f));
    computeUnicodeGlyphMetrics({}, 16u, 0x3000u, sx, iw, dw, adv);
    CHECK(adv == doctest::Approx(8.0f));

    float outP22 = 0.f, outP32 = 0.f;
    adjustThermalDepthProjectionForArke(-1.000010f, -0.025000f, -1.0000488f, -0.0250012f, outP22, outP32);
    CHECK(outP22 == doctest::Approx(-1.0000976f).epsilon(1e-5));
    CHECK(outP32 == doctest::Approx(-0.0500024f).epsilon(1e-5));
    float const entZ   = 0.992761f;
    float const dScene = outP32 / (entZ + outP22);
    CHECK(dScene > 6.7f);
    CHECK(dScene < 7.0f);

    adjustThermalDepthProjectionForArke(-1.000010f, -0.025000f, 0.0f, 0.0f, outP22, outP32);
    CHECK(outP22 == doctest::Approx(-1.000020f).epsilon(1e-5));
    CHECK(outP32 == doctest::Approx(-0.050000f).epsilon(1e-5));

    std::string_view const hlsl = kScopeLensHlsl;
    CHECK(hlsl.find("sceneZ <= gP2.y") != std::string_view::npos);
    CHECK(hlsl.find("gP2.z > 0.5f") != std::string_view::npos);
    CHECK(hlsl.find("maxCoord.y - coord.y") != std::string_view::npos);
}

TEST_CASE("encodeThermalDepthDiagColor distinguishes hand, rogue near, mid, and sky bands") {
    using namespace tacz::model::scope;

    auto const invalid = encodeThermalDepthDiagColor(-1.0f, 5.0f, 0.565f);
    CHECK(invalid.r == 40);
    CHECK(invalid.g == 0);
    CHECK(invalid.b == 40);

    auto const hand = encodeThermalDepthDiagColor(0.55f, 0.11f, 0.565f);
    CHECK(hand.r == 255);
    CHECK(hand.b == 0);

    auto const rogueNear = encodeThermalDepthDiagColor(0.85f, 0.35f, 0.565f);
    CHECK(rogueNear.r == 255);
    CHECK(rogueNear.g == 0);
    CHECK(rogueNear.b == 255);

    auto const midClose = encodeThermalDepthDiagColor(0.96f, 1.5f, 0.565f);
    CHECK(midClose.r == 0);
    CHECK(midClose.g == 255);
    CHECK(midClose.b > 0);

    auto const midFar = encodeThermalDepthDiagColor(0.99f, 8.0f, 0.565f);
    CHECK(midFar.r > 0);
    CHECK(midFar.g == 255);
    CHECK(midFar.b == 0);

    auto const sky = encodeThermalDepthDiagColor(1.0f, 100.0f, 0.565f);
    CHECK(sky.r == 0);
    CHECK(sky.g == 0);
    CHECK(sky.b == 0);
}
