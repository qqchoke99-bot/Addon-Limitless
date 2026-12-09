#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <cstdlib>

#include "model/LabPbrConverter.h"

using namespace tacz::model;

TEST_CASE("LabPBR specular conversion rejects invalid dimensions and short buffers") {
    constexpr std::array<uint8_t, 4> pixel{200, 40, 32, 255};

    CHECK(convertLabPbrSpecularToMers(pixel, 0, 1).empty());
    CHECK(convertLabPbrSpecularToMers(pixel, 1, 0).empty());
    CHECK(convertLabPbrSpecularToMers(pixel, -1, 1).empty());
    CHECK(convertLabPbrSpecularToMers(pixel, 1, -1).empty());
    CHECK(convertLabPbrSpecularToMers(pixel, 2, 1).empty());
}

TEST_CASE("LabPBR specular conversion maps a dielectric pixel to MERS") {
    constexpr std::array<uint8_t, 4> pixel{200, 40, 32, 255};
    auto const mers = convertLabPbrSpecularToMers(pixel, 1, 1);

    REQUIRE(mers.size() == pixel.size());
    CHECK(mers[0] == 0);
    CHECK(mers[1] == 0);
    CHECK(mers[2] == 55);
    CHECK(mers[3] == 0);
}

TEST_CASE("LabPBR specular conversion maps metalness, emissivity, and subsurface scattering to MERS") {
    constexpr std::array<uint8_t, 4> pixel{255, 235, 255, 180};
    auto const mers = convertLabPbrSpecularToMers(pixel, 1, 1);

    REQUIRE(mers.size() == pixel.size());
    CHECK(mers[0] == 204);
    CHECK(mers[1] == 181);
    CHECK(mers[2] == 0);
    CHECK(mers[3] == 255);

    constexpr std::array<uint8_t, 4> paintedMetal{120, 230, 0, 255};
    auto const paintedMers = convertLabPbrSpecularToMers(paintedMetal, 1, 1);
    REQUIRE(paintedMers.size() == 4);
    CHECK(paintedMers[0] == 166);

    constexpr std::array<uint8_t, 4> maxEmit{255, 40, 0, 254};
    auto const maxMers = convertLabPbrSpecularToMers(maxEmit, 1, 1);
    REQUIRE(maxMers.size() == 4);
    CHECK(maxMers[1] == 255);

    constexpr std::array<uint8_t, 4> noEmit{255, 40, 0, 255};
    auto const noneMers = convertLabPbrSpecularToMers(noEmit, 1, 1);
    REQUIRE(noneMers.size() == 4);
    CHECK(noneMers[1] == 0);
}

TEST_CASE("LabPBR normal conversion rejects invalid dimensions and short buffers") {
    constexpr std::array<uint8_t, 4> pixel{128, 128, 255, 255};

    CHECK(convertLabPbrNormalToBedrock(pixel, 0, 1).empty());
    CHECK(convertLabPbrNormalToBedrock(pixel, 1, 0).empty());
    CHECK(convertLabPbrNormalToBedrock(pixel, -1, 1).empty());
    CHECK(convertLabPbrNormalToBedrock(pixel, 1, -1).empty());
    CHECK(convertLabPbrNormalToBedrock(pixel, 2, 1).empty());
}

TEST_CASE("LabPBR normal conversion preserves flat normals and replaces invalid XY") {
    constexpr std::array<uint8_t, 4> pixel{128, 128, 255, 255};
    auto const normal = convertLabPbrNormalToBedrock(pixel, 1, 1);

    REQUIRE(normal.size() == pixel.size());
    CHECK(normal[0] == 128);
    CHECK(normal[1] == 128);
    CHECK(normal[2] == 255);
    CHECK(normal[3] == 255);

    constexpr std::array<uint8_t, 4> invalidPixel{0, 0, 0, 255};
    CHECK(convertLabPbrNormalToBedrock(invalidPixel, 1, 1) == normal);
}

TEST_CASE("LabPBR normal conversion reconstructs Z and sets alpha for a tilted normal") {
    constexpr std::array<uint8_t, 4> pixel{255, 128, 200, 128};
    auto const normal = convertLabPbrNormalToBedrock(pixel, 1, 1);

    REQUIRE(normal.size() == pixel.size());
    CHECK(normal[0] == 255);
    CHECK(normal[1] == 128);
    CHECK(std::abs(static_cast<int>(normal[2]) - 128) <= 1);
    CHECK(normal[3] == 255);

    // Out-of-circle XY renormalizes to unit length with nz == 0 (128).
    constexpr std::array<uint8_t, 4> cornerPixel{255, 255, 255, 255};
    auto const corner = convertLabPbrNormalToBedrock(cornerPixel, 1, 1);
    REQUIRE(corner.size() == 4);
    float const cx = (corner[0] / 255.f) * 2.f - 1.f;
    float const cy = (corner[1] / 255.f) * 2.f - 1.f;
    CHECK(std::abs(cx * cx + cy * cy - 1.0f) < 0.02f);
    CHECK(std::abs(static_cast<int>(corner[2]) - 128) <= 1);
}

TEST_CASE("LabPBR normal conversion synthesizes tangent normals from _n.A heightmap when XY is flat") {
    // 3x3 flat RG=(128,128) with center raised bump A=255 over A=64 background.
    std::vector<uint8_t> img(3 * 3 * 4);
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 3; ++x) {
            size_t const i = (static_cast<size_t>(y) * 3 + static_cast<size_t>(x)) * 4;
            img[i]     = 128;
            img[i + 1] = 128;
            img[i + 2] = 255;
            img[i + 3] = (x == 1 && y == 1) ? 255 : 64;
        }
    }
    auto const out = convertLabPbrNormalToBedrock(img, 3, 3);
    REQUIRE(out.size() == img.size());
    auto px = [&](int x, int y) {
        size_t const i = (static_cast<size_t>(y) * 3 + static_cast<size_t>(x)) * 4;
        return std::array<uint8_t, 4>{out[i], out[i + 1], out[i + 2], out[i + 3]};
    };
    CHECK(px(0, 1)[0] < 120); // left slope faces -X
    CHECK(px(2, 1)[0] > 136); // right slope faces +X
    CHECK(px(1, 0)[1] > 136); // top slope faces +Y (OpenGL)
    CHECK(px(1, 2)[1] < 120); // bottom slope faces -Y
    CHECK(px(1, 1)[2] >= 254); // apex nearly flat +Z
}

TEST_CASE("LabPBR companion asset path appends a normal-map suffix") {
    CHECK(pbrCompanionAssetPath({"tacz", "gun/uv/hk416a5"}, "_n") ==
          "assets/tacz/textures/gun/uv/hk416a5_n.png");
}

TEST_CASE("LabPBR companion asset path replaces the existing PNG extension") {
    CHECK(pbrCompanionAssetPath({"tacz", "gun/uv/hk416a5.png"}, "_s") ==
          "assets/tacz/textures/gun/uv/hk416a5_s.png");
}
