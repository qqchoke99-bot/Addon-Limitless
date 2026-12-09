#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "model/TooltipStyle.h"
#include "pack/AttachmentCompatibility.h"
#include "pack/GunPackLoader.h"
#include "pack/ItemTooltip.h"

namespace {
namespace tip = tacz::model::tooltip;
namespace pk = tacz::pack;

constexpr float quietNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float infinity = std::numeric_limits<float>::infinity();

void checkGridLayout(tip::AttachmentGridLayout const& actual, tip::AttachmentGridLayout const& expected) {
    CHECK(actual.contentWidth == expected.contentWidth);
    CHECK(actual.contentHeight == expected.contentHeight);
    CHECK(actual.bannerY == expected.bannerY);
    CHECK(actual.iconsY == expected.iconsY);
    CHECK(actual.lowerTextY == expected.lowerTextY);
}

void checkIconsFitGrid(tip::AttachmentGridLayout const& grid, tip::BoxLayout const& box, std::size_t gunCount) {
    float const iconSize = tip::SupportedGunIconSize * box.scale;
    float const minX = box.textX + tip::SupportInset * box.scale;
    float const maxX = box.textX + box.textW - tip::SupportInset * box.scale;
    float const minY = box.textY + grid.iconsY * box.scale;
    float const maxY = box.textY + grid.lowerTextY * box.scale;
    for (std::size_t i = 0; i < gunCount; ++i) {
        CAPTURE(i);
        float const x = minX + static_cast<float>(i % tip::SupportedGunColumns) * iconSize;
        float const y = box.textY + (grid.iconsY + static_cast<float>(i / tip::SupportedGunColumns) * tip::SupportedGunRowPitch) * box.scale;
        CHECK(x >= minX - 1e-4f);
        CHECK(x + iconSize <= maxX + 1e-4f);
        CHECK(y >= minY - 1e-4f);
        CHECK(y + iconSize <= maxY + 1e-4f);
    }
}

pk::GunPackRegistry loadFolderFixture(std::filesystem::path const& root) {
    pk::GunPackRegistry packs;
    std::vector<std::unique_ptr<pk::PackSource>> sources;
    sources.push_back(pk::openFolderPack(root));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    return packs;
}

pk::GunPackRegistry const& defaultPacks() {
    static auto const packs = loadFolderFixture(std::filesystem::path(TACZ_DEFAULT_PACK_DIR));
    return packs;
}

pk::GunPackRegistry const& reference120Packs() {
    static auto const packs = loadFolderFixture(
        std::filesystem::path(TACZ_PROJECT_DIR) / "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun");
    return packs;
}

std::vector<pk::ResourceId> expectedSupportedGuns(pk::GunPackRegistry const& packs, pk::AttachmentEntry const& entry) {
    auto const tags = pk::attachmentRuleTags(packs);
    auto const attachmentId = entry.id.toString();
    std::string_view type = entry.index.type;
    for (auto const& names : tacz::gun::AttachmentTypes) {
        if (names.serialized == type) {
            type = names.constant;
            break;
        }
    }
    std::vector<pk::ResourceId> expected;
    for (auto const& [id, gun] : packs.guns()) {
        if (tacz::gun::allowAttachment(id.toString(), attachmentId, type, tags, &gun.data.allowAttachmentTypes)) {
            expected.push_back(id);
        }
    }
    return expected;
}

class SyntheticIconPack final : public pk::PackSource {
public:
    std::string label;
    std::map<std::string, std::string> files;

    explicit SyntheticIconPack(std::string name) : label(std::move(name)) {
        files["gunpack.meta.json"] = R"({"namespace":"demo","name":"pack.demo.name","version":"1.0.0"})";
        files["assets/demo/gunpack_info.json"] = R"({"name":"pack.demo.name"})";
        files["assets/demo/lang/en_us.json"] = nlohmann::json{
            {"pack.demo.name", "Demo Armory Pack"},
            {"demo.attachment.laser", "Tactical Laser"},
            {"demo.attachment.laser.tip", "First line\nSecond line"},
        }.dump();
    }

    std::string const& name() const override { return label; }

    std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> out;
        for (auto const& [path, content] : files) {
            if (path.starts_with(prefix)) out.push_back(path);
        }
        return out;
    }

    std::optional<std::string> read(std::string_view path) const override {
        auto it = files.find(std::string(path));
        return it == files.end() ? std::nullopt : std::optional(it->second);
    }
};

std::string indexedName(char const* prefix, std::size_t index) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%s_%02zu", prefix, index);
    return buf;
}
} // namespace

TEST_SUITE("AttachmentGunIconGridTests") {

TEST_CASE("computeAttachmentGridLayout handles 0, 1..15, 16, and 17 gun counts") {
    SUBCASE("0 guns keeps textMaxWidth and adds zero icon rows") {
        for (float const textMaxWidth : {12.f, 128.f, 300.f}) {
            CAPTURE(textMaxWidth);
            auto const grid = tip::computeAttachmentGridLayout(textMaxWidth, 10.f, 4, 2, 0);
            float const expectedBannerY = 4.f * 10.f + tip::TitleGap + 3.f;
            float const expectedIconsY = expectedBannerY + 11.f + 4.f;
            float const expectedLowerY = expectedIconsY + tip::ExpandedFooterGap;
            checkGridLayout(grid, {
                .contentWidth = textMaxWidth,
                .contentHeight = expectedLowerY + 2.f * 10.f,
                .bannerY = expectedBannerY,
                .iconsY = expectedIconsY,
                .lowerTextY = expectedLowerY,
            });
        }
    }

    SUBCASE("1 to 15 guns stay on one row and widen to max(textMaxWidth, count * 16 + 4)") {
        auto const fiveNarrow = tip::computeAttachmentGridLayout(60.f, 10.f, 3, 1, 5);
        checkGridLayout(fiveNarrow, {
            .contentWidth = 84.f,
            .contentHeight = (35.f + 15.f + 16.f + 6.f) + 10.f,
            .bannerY = 35.f,
            .iconsY = 50.f,
            .lowerTextY = 72.f,
        });

        auto const fiveWide = tip::computeAttachmentGridLayout(140.f, 10.f, 3, 1, 5);
        CHECK(fiveWide.contentWidth == 140.f);
        CHECK(fiveWide.lowerTextY == fiveWide.iconsY + 16.f + 6.f);

        for (std::size_t gunCount = 1; gunCount <= 15; ++gunCount) {
            CAPTURE(gunCount);
            float const minGridWidth = static_cast<float>(gunCount) * 16.f + 4.f;
            auto const narrow = tip::computeAttachmentGridLayout(18.f, 10.f, 2, 1, gunCount);
            auto const wide = tip::computeAttachmentGridLayout(275.f, 10.f, 2, 1, gunCount);
            CHECK(narrow.contentWidth == std::max(18.f, minGridWidth));
            CHECK(wide.contentWidth == 275.f);
            CHECK(narrow.bannerY == 25.f);
            CHECK(narrow.iconsY == 40.f);
            CHECK(narrow.lowerTextY == narrow.iconsY + 16.f + 6.f);
            CHECK(narrow.contentHeight == narrow.lowerTextY + 10.f);
        }
    }

    SUBCASE("16 guns fill a single 260px row without wrapping") {
        auto const narrow = tip::computeAttachmentGridLayout(120.f, 10.f, 4, 1, 16);
        checkGridLayout(narrow, {
            .contentWidth = 260.f,
            .contentHeight = 92.f,
            .bannerY = 45.f,
            .iconsY = 60.f,
            .lowerTextY = 82.f,
        });

        auto const wide = tip::computeAttachmentGridLayout(290.f, 10.f, 4, 1, 16);
        CHECK(wide.contentWidth == 290.f);
        CHECK(wide.lowerTextY == wide.iconsY + 16.f + 6.f);
    }

    SUBCASE("17 guns wrap to two rows at 260px width unless text is wider") {
        auto const narrow = tip::computeAttachmentGridLayout(120.f, 10.f, 4, 1, 17);
        checkGridLayout(narrow, {
            .contentWidth = 260.f,
            .contentHeight = 110.f,
            .bannerY = 45.f,
            .iconsY = 60.f,
            .lowerTextY = 60.f + 18.f + 16.f + 6.f,
        });

        auto const wide = tip::computeAttachmentGridLayout(312.f, 10.f, 4, 1, 17);
        CHECK(wide.contentWidth == 312.f);
        CHECK(wide.lowerTextY == wide.iconsY + 18.f + 16.f + 6.f);

        auto const twoFullRows = tip::computeAttachmentGridLayout(120.f, 10.f, 4, 1, 32);
        auto const threeRows = tip::computeAttachmentGridLayout(120.f, 10.f, 4, 1, 33);
        CHECK(twoFullRows.lowerTextY == twoFullRows.iconsY + 18.f + 16.f + 6.f);
        CHECK(threeRows.lowerTextY == threeRows.iconsY + 2.f * 18.f + 16.f + 6.f);
    }
}

TEST_CASE("ccrp:laser_peq15 219-gun grid fits at scale 1 inside a 640x356 viewport") {
    auto const grid = tip::computeAttachmentGridLayout(120.f, 10.f, 5, 1, 219);
    checkGridLayout(grid, {
        .contentWidth = 260.f,
        .contentHeight = 336.f,
        .bannerY = 55.f,
        .iconsY = 70.f,
        .lowerTextY = 326.f,
    });

    for (auto const [cursorX, cursorY] : {std::pair{180.f, 160.f}, std::pair{520.f, 320.f}, std::pair{20.f, 10.f}}) {
        CAPTURE(cursorX);
        CAPTURE(cursorY);
        auto const box = tip::computeTooltipLayout(cursorX, cursorY, grid.contentWidth, grid.contentHeight, 640.f, 356.f);
        CHECK(box.scale == 1.f);
        CHECK(box.boxW == 269.f);
        CHECK(box.boxH == 344.f);
        CHECK(box.textW == 260.f);
        CHECK(box.textH == 336.f);
        CHECK(box.lineStep == 0.f);
        CHECK(box.boxX >= tip::ViewportMargin);
        CHECK(box.boxY >= tip::ViewportMargin);
        CHECK(box.boxX + box.boxW <= 640.f - tip::ViewportMargin);
        CHECK(box.boxY + box.boxH <= 356.f - tip::ViewportMargin);
        checkIconsFitGrid(grid, box, 219);
    }
}

TEST_CASE("oversized 400-gun grid scales down uniformly and clamps inside viewport margins") {
    auto const grid = tip::computeAttachmentGridLayout(120.f, 10.f, 5, 1, 400);
    checkGridLayout(grid, {
        .contentWidth = 260.f,
        .contentHeight = 534.f,
        .bannerY = 55.f,
        .iconsY = 70.f,
        .lowerTextY = 524.f,
    });

    float const expectedScale = (346.f - 2.f * tip::ViewportMargin) / (grid.contentHeight + tip::PadTop + tip::PadBottom);
    REQUIRE(expectedScale > 0.f);
    REQUIRE(expectedScale < 1.f);

    for (auto const [cursorX, cursorY] : {
             std::pair{0.f, 0.f},
             std::pair{320.f, 173.f},
             std::pair{639.f, 345.f},
             std::pair{-40.f, 500.f},
         }) {
        CAPTURE(cursorX);
        CAPTURE(cursorY);
        auto const box = tip::computeTooltipLayout(cursorX, cursorY, grid.contentWidth, grid.contentHeight, 640.f, 346.f);
        CHECK(box.scale > 0.f);
        CHECK(box.scale < 1.f);
        CHECK(box.scale == doctest::Approx(expectedScale));
        CHECK(box.boxW == doctest::Approx(269.f * box.scale));
        CHECK(box.boxH == doctest::Approx(542.f * box.scale));
        CHECK(box.textW == doctest::Approx(260.f * box.scale));
        CHECK(box.textH == doctest::Approx(534.f * box.scale));
        CHECK(box.textX == doctest::Approx(box.boxX + tip::PadLeft * box.scale));
        CHECK(box.textY == doctest::Approx(box.boxY + tip::PadTop * box.scale));
        CHECK(box.boxX >= tip::ViewportMargin);
        CHECK(box.boxY >= tip::ViewportMargin);
        CHECK(box.boxX + box.boxW <= 640.f - tip::ViewportMargin + 1e-4f);
        CHECK(box.boxY + box.boxH <= 346.f - tip::ViewportMargin + 1e-4f);
        checkIconsFitGrid(grid, box, 400);
    }

    SUBCASE("width-limited viewport also scales uniformly and degenerate raw sizes return empty") {
        auto const widthLimited = tip::computeTooltipLayout(100.f, 100.f, 260.f, 100.f, 200.f, 400.f);
        CHECK(widthLimited.scale == doctest::Approx((200.f - 2.f * tip::ViewportMargin) / 269.f));
        CHECK(widthLimited.boxX >= tip::ViewportMargin);
        CHECK(widthLimited.boxX + widthLimited.boxW <= 200.f - tip::ViewportMargin + 1e-4f);

        for (float const bad : {0.f, -5.f, quietNaN, infinity, -infinity}) {
            CAPTURE(bad);
            CHECK(tip::computeTooltipLayout(10.f, 10.f, bad, 100.f, 640.f, 346.f).scale == 0.f);
            CHECK(tip::computeTooltipLayout(10.f, 10.f, 100.f, bad, 640.f, 346.f).scale == 0.f);
        }
    }
}

TEST_CASE("buildAttachmentTooltip populates rich sections and uncapped default-pack gun slot icons") {
    SUBCASE("TACZ_DEFAULT_PACK_DIR scope and laser attachments") {
        auto const& packs = defaultPacks();
        pk::ResourceId const scopeId{"tacz", "scope_acog_ta31"};
        auto const* scopeEntry = packs.attachment(scopeId);
        REQUIRE(scopeEntry != nullptr);

        std::array<std::string, 2> const lore{"Issued optic", "Line A\nLine B"};
        auto const rich = pk::buildAttachmentTooltip(packs, scopeId, "en_us", {}, {}, lore);

        REQUIRE(rich.upperLines.size() == 4);
        CHECK(rich.upperLines[0].starts_with("§r§f"));
        CHECK(rich.upperLines[1].find("x2.5") != std::string::npos);
        CHECK(rich.upperLines[2] == "§c+ ADS Time§r");
        CHECK(rich.upperLines[3] == "§c+ Weight§r");
        CHECK(rich.shiftHint == "§7" + packs.localize("tooltip.tacz.attachment.yaw.shift", "en_us") + "§r");
        CHECK(rich.supportBanner == packs.localize("tooltip.tacz.attachment.yaw.support", "en_us"));

        auto const expectedGuns = expectedSupportedGuns(packs, *scopeEntry);
        REQUIRE(expectedGuns.size() > pk::AttachmentGunNameLimit);
        REQUIRE(rich.supportedGuns.size() == expectedGuns.size());
        for (std::size_t i = 0; i < expectedGuns.size(); ++i) {
            CAPTURE(i);
            CHECK(rich.supportedGuns[i].id == expectedGuns[i]);
            REQUIRE(rich.supportedGuns[i].icon.has_value());
            CHECK(rich.supportedGuns[i].icon->starts_with("assets/tacz/textures/gun/slot/"));
            CHECK(rich.supportedGuns[i].icon->ends_with(".png"));
            CHECK(packs.hasFile(*rich.supportedGuns[i].icon));
            CHECK(rich.supportedGuns[i].icon == pk::itemIcon(packs, {pk::ItemKind::Gun, expectedGuns[i]}));
        }

        REQUIRE(rich.lowerLines.size() == 4);
        CHECK(rich.lowerLines[0].starts_with("§9§o"));
        CHECK(rich.lowerLines[1] == "§r§7Issued optic§r");
        CHECK(rich.lowerLines[2] == "§r§7Line A");
        CHECK(rich.lowerLines[3] == "Line B§r");

        pk::ResourceId const laserId{"tacz", "laser_lopro"};
        auto const* laserEntry = packs.attachment(laserId);
        REQUIRE(laserEntry != nullptr);
        auto const defaultLaser = pk::buildAttachmentTooltip(packs, laserId, "en_us");
        REQUIRE(defaultLaser.upperLines.size() >= 2);
        CHECK(defaultLaser.upperLines[1] == "§4Laser Color: #FF0000§r");
        CHECK(defaultLaser.supportedGuns.size() == expectedSupportedGuns(packs, *laserEntry).size());
        CHECK_FALSE(defaultLaser.supportedGuns.empty());

        pk::TooltipState customLaserState;
        customLaserState.laserColor = 0x00FF00;
        auto const greenLaser = pk::buildAttachmentTooltip(packs, laserId, "en_us", customLaserState);
        REQUIRE(greenLaser.upperLines.size() == defaultLaser.upperLines.size());
        CHECK(greenLaser.upperLines[1] == "§2Laser Color: #00FF00§r");
    }

    SUBCASE("TACZ 1.2.0 laser_peq15 rich tooltip preserves laser color, modifiers, and full gun list") {
        auto const& packs = reference120Packs();
        pk::ResourceId const peqId{"tacz", "laser_peq15"};
        auto const* peqEntry = packs.attachment(peqId);
        REQUIRE(peqEntry != nullptr);

        auto const rich = pk::buildAttachmentTooltip(packs, peqId, "zh_cn");
        REQUIRE(rich.upperLines.size() == 6);
        CHECK(rich.upperLines[0].find("laser_peq15") != std::string::npos);
        CHECK(rich.upperLines[1] == "§c镭射颜色: #FF6060§r");
        CHECK(rich.upperLines[2] == "§a- 开镜时间§r");
        CHECK(rich.upperLines[3] == "§a+ 瞄准精度§r");
        CHECK(rich.upperLines[4] == "§a+ 潜行射击精度§r");
        CHECK(rich.upperLines[5] == "§c+ 重量§r");
        CHECK(rich.supportBanner == packs.localize("tooltip.tacz.attachment.yaw.support", "zh_cn"));

        auto const expectedGuns = expectedSupportedGuns(packs, *peqEntry);
        CHECK(rich.supportedGuns.size() == expectedGuns.size());
        CHECK(rich.supportedGuns.size() > pk::AttachmentGunNameLimit);
    }
}

TEST_CASE("buildAttachmentTooltip resolves slot PNGs and reports nullopt when a gun lacks a slot PNG") {
    auto source = std::make_unique<SyntheticIconPack>("synthetic");
    source->files["data/demo/index/attachments/test_laser.json"] = R"({
        "name": "demo.attachment.laser",
        "tooltip": "demo.attachment.laser.tip",
        "data": "demo:test_laser_data",
        "display": "demo:test_laser_display",
        "type": "laser"
    })";
    source->files["data/demo/data/attachments/test_laser_data.json"] = R"({
        "weight": 0.15,
        "ads": {"addend": -0.05}
    })";
    source->files["assets/demo/display/attachments/test_laser_display.json"] = R"({
        "slot": "demo:attachment/slot/test_laser",
        "model": "demo:attachment/test_laser_geo",
        "texture": "demo:attachment/uv/test_laser",
        "laser": {"default_color": "0x55FF55"}
    })";

    constexpr std::size_t allowedCount = 20;
    for (std::size_t i = 0; i < allowedCount; ++i) {
        auto const gunName = indexedName("gun", i);
        auto const displayId = i >= 18 ? std::string("demo:missing_display") : ("demo:" + gunName + "_display");
        source->files["data/demo/index/guns/" + gunName + ".json"] = nlohmann::json{
            {"name", "demo.gun." + gunName},
            {"data", "demo:" + gunName + "_data"},
            {"display", displayId},
            {"type", "rifle"},
        }.dump();
        source->files["data/demo/data/guns/" + gunName + "_data.json"] = R"({
            "ammo": "demo:ammo",
            "ammo_amount": 30,
            "bolt": "closed_bolt",
            "rpm": 600,
            "bullet": {"damage": 8},
            "reload": {"type": "magazine"},
            "fire_mode": ["semi"],
            "allow_attachment_types": ["laser"]
        })";
        source->files["data/demo/tacz_tags/attachments/allow_attachments/" + gunName + ".json"] = R"(["demo:test_laser"])";

        if (i < 12) {
            source->files["assets/demo/display/guns/" + gunName + "_display.json"] = nlohmann::json{
                {"model_type", "default"},
                {"model", "demo:gun/geo"},
                {"texture", "demo:gun/uv"},
                {"slot", "demo:gun/slot/" + gunName},
            }.dump();
            source->files["assets/demo/textures/gun/slot/" + gunName + ".png"] = "png-stub";
        } else if (i < 16) {
            source->files["assets/demo/display/guns/" + gunName + "_display.json"] = nlohmann::json{
                {"model_type", "default"},
                {"model", "demo:gun/geo"},
                {"texture", "demo:gun/uv"},
                {"slot", "demo:gun/slot/" + gunName},
            }.dump();
            // Intentionally omit assets/demo/textures/gun/slot/<gunName>.png.
        } else if (i < 18) {
            source->files["assets/demo/display/guns/" + gunName + "_display.json"] = R"({
                "model_type": "default",
                "model": "demo:gun/geo",
                "texture": "demo:gun/uv"
            })";
        }
    }

    // Disallowed guns must not leak into supportedGuns even if they have slot PNGs.
    source->files["data/demo/index/guns/zz_blocked_type.json"] = R"({
        "name": "demo.gun.blocked_type",
        "data": "demo:zz_blocked_type_data",
        "display": "demo:gun_00_display",
        "type": "rifle"
    })";
    source->files["data/demo/data/guns/zz_blocked_type_data.json"] = R"({
        "ammo": "demo:ammo",
        "ammo_amount": 30,
        "bolt": "closed_bolt",
        "rpm": 600,
        "bullet": {"damage": 8},
        "reload": {"type": "magazine"},
        "fire_mode": ["semi"],
        "allow_attachment_types": ["scope"]
    })";
    source->files["data/demo/tacz_tags/attachments/allow_attachments/zz_blocked_type.json"] = R"(["demo:test_laser"])";

    source->files["data/demo/index/guns/zz_blocked_tag.json"] = R"({
        "name": "demo.gun.blocked_tag",
        "data": "demo:gun_00_data",
        "display": "demo:gun_00_display",
        "type": "rifle"
    })";
    source->files["data/demo/tacz_tags/attachments/allow_attachments/zz_blocked_tag.json"] = R"(["demo:other_laser"])";

    pk::GunPackRegistry packs;
    std::vector<std::unique_ptr<pk::PackSource>> sources;
    sources.push_back(std::move(source));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    pk::ResourceId const laserId{"demo", "test_laser"};
    std::array<std::string, 1> const lore{"Custom bench note"};
    auto const rich = pk::buildAttachmentTooltip(packs, laserId, "en_us", {}, "§eRenamed PEQ", lore);

    REQUIRE(rich.upperLines.size() == 6);
    CHECK(rich.upperLines[0] == "§r§fRenamed PEQ§r");
    CHECK(rich.upperLines[1] == "§7First line§r");
    CHECK(rich.upperLines[2] == "§7Second line§r");
    CHECK(rich.upperLines[3] == "§aLaser Color: #55FF55§r");
    CHECK(rich.upperLines[4] == "§a- ADS Time§r");
    CHECK(rich.upperLines[5] == "§c+ Weight§r");
    CHECK(rich.shiftHint == "§7" + packs.localize("tooltip.tacz.attachment.yaw.shift", "en_us") + "§r");
    CHECK(rich.supportBanner == packs.localize("tooltip.tacz.attachment.yaw.support", "en_us"));
    CHECK(rich.lowerLines == std::vector<std::string>{"§9§oDemo Armory Pack§r", "§r§7Custom bench note§r"});

    REQUIRE(rich.supportedGuns.size() == allowedCount);
    for (std::size_t i = 0; i < allowedCount; ++i) {
        CAPTURE(i);
        auto const gunName = indexedName("gun", i);
        CHECK(rich.supportedGuns[i].id == pk::ResourceId{"demo", gunName});
        if (i < 12) {
            CHECK(rich.supportedGuns[i].icon == std::optional<std::string>("assets/demo/textures/gun/slot/" + gunName + ".png"));
        } else {
            CHECK_FALSE(rich.supportedGuns[i].icon.has_value());
        }
    }

    SUBCASE("unknown attachment id returns title-only upper section, no support grid, and keeps custom lore") {
        auto const missing = pk::buildAttachmentTooltip(packs, {"demo", "missing"}, "en_us", {}, {}, lore);
        CHECK(missing.upperLines == std::vector<std::string>{"§r§fdemo:missing§r"});
        CHECK(missing.shiftHint.empty());
        CHECK_FALSE(missing.supportBanner.has_value());
        CHECK(missing.supportedGuns.empty());
        CHECK(missing.lowerLines == std::vector<std::string>{"§r§7Custom bench note§r"});
        CHECK(missing.textLines(false) == missing.textLines(true));
    }
}

TEST_CASE("AttachmentRichTooltip textLines stay distinct across Shift states and buildItemTooltip stays compatible") {
    auto const& packs = defaultPacks();
    pk::ResourceId const scopeId{"tacz", "scope_acog_ta31"};
    pk::ItemIdentity const scopeIdentity{pk::ItemKind::Attachment, scopeId};

    auto const rich = pk::buildAttachmentTooltip(packs, scopeId, "en_us");
    CHECK(rich == pk::buildAttachmentTooltip(packs, scopeId, "en_us", pk::TooltipState{.attachmentShift = true}));

    auto const collapsed = rich.textLines(false);
    auto const expanded = rich.textLines(true);
    CHECK(collapsed != expanded);
    REQUIRE(rich.supportBanner.has_value());
    CHECK(collapsed.size() == rich.upperLines.size() + 1 + rich.lowerLines.size());
    CHECK(expanded.size() == rich.upperLines.size() + 1 + rich.lowerLines.size());
    CHECK(collapsed[rich.upperLines.size()] == rich.shiftHint);
    CHECK(expanded[rich.upperLines.size()] == "§7" + *rich.supportBanner + "§r");
    CHECK(std::find(collapsed.begin(), collapsed.end(), "§7" + *rich.supportBanner + "§r") == collapsed.end());
    CHECK(std::find(expanded.begin(), expanded.end(), rich.shiftHint) == expanded.end());

    // PackItem hover cache appends an invisible per-id marker to upperLines.front().
    auto markedA = rich;
    auto markedB = rich;
    markedA.upperLines.front() += pk::tooltipIdentityMarker("tacz:scope_acog_ta31");
    markedB.upperLines.front() += pk::tooltipIdentityMarker("other:scope_acog_ta31");
    pk::AttachmentTooltipVariants const variantsA{
        pk::ItemTooltip{markedA.textLines(false), std::nullopt}.text(),
        pk::ItemTooltip{markedA.textLines(true), std::nullopt}.text(),
    };
    pk::AttachmentTooltipVariants const variantsB{
        pk::ItemTooltip{markedB.textLines(false), std::nullopt}.text(),
        pk::ItemTooltip{markedB.textLines(true), std::nullopt}.text(),
    };
    CHECK(variantsA.collapsed != variantsA.expanded);
    CHECK(variantsA.collapsed != variantsB.collapsed);
    CHECK(variantsA.expanded != variantsB.expanded);
    CHECK(variantsA.select(false) == variantsA.collapsed);
    CHECK(variantsA.select(true) == variantsA.expanded);

    // Legacy buildItemTooltip text path remains backward-compatible for unshifted and shifted callers.
    auto const legacyPlain = pk::buildItemTooltip(packs, scopeIdentity, "en_us");
    CHECK(legacyPlain.lines == collapsed);

    auto const legacyShifted = pk::buildItemTooltip(packs, scopeIdentity, "en_us", pk::TooltipState{.attachmentShift = true});
    REQUIRE(rich.supportedGuns.size() > pk::AttachmentGunNameLimit);
    std::size_t const expectedShiftedCount = rich.upperLines.size() + 1 + pk::AttachmentGunNameLimit + 1 + rich.lowerLines.size();
    REQUIRE(legacyShifted.lines.size() == expectedShiftedCount);
    CHECK(legacyShifted.lines[rich.upperLines.size()] == "§7" + *rich.supportBanner + "§r");
    for (std::size_t i = 0; i < pk::AttachmentGunNameLimit; ++i) {
        CAPTURE(i);
        auto const expectedGunLine = "§7" + pk::itemName(packs, {pk::ItemKind::Gun, rich.supportedGuns[i].id}, "en_us") + "§r";
        CHECK(legacyShifted.lines[rich.upperLines.size() + 1 + i] == expectedGunLine);
    }
    auto const omitted = std::to_string(rich.supportedGuns.size() - pk::AttachmentGunNameLimit);
    CHECK(legacyShifted.lines[rich.upperLines.size() + 1 + pk::AttachmentGunNameLimit] == "§7... and " + omitted + " more guns§r");
    CHECK(legacyShifted.lines.back() == rich.lowerLines.back());
}

TEST_CASE("synthetic 219-gun ccrp:laser_peq15 rich tooltip integrates end-to-end with grid and box layout") {
    auto source = std::make_unique<SyntheticIconPack>("ccrp");
    source->files["gunpack.meta.json"] = R"({"namespace":"ccrp","name":"pack.ccrp.name","version":"1.0.0"})";
    source->files["assets/ccrp/gunpack_info.json"] = R"({"name":"pack.ccrp.name"})";
    source->files["assets/ccrp/lang/en_us.json"] = nlohmann::json{
        {"pack.ccrp.name", "§6CCRP§r§n Pack"},
        {"ccrp.attachment.laser_peq15.name", "AN/PEQ-15"},
    }.dump();
    source->files["data/ccrp/index/attachments/laser_peq15.json"] = R"({
        "name": "ccrp.attachment.laser_peq15.name",
        "data": "ccrp:laser_peq15_data",
        "display": "ccrp:laser_peq15_display",
        "type": "laser"
    })";
    // Title + laser color + 3 modifiers = 5 upperLines; pack footer = 1 lowerLine.
    source->files["data/ccrp/data/attachments/laser_peq15_data.json"] = R"({
        "weight": 0.2,
        "ads": {"addend": -0.02},
        "aim_inaccuracy": {"percent": -0.1}
    })";
    source->files["assets/ccrp/display/attachments/laser_peq15_display.json"] = R"({
        "slot": "ccrp:attachment/slot/laser_peq15",
        "model": "ccrp:attachment/laser_peq15_geo",
        "texture": "ccrp:attachment/uv/laser_peq15",
        "laser": {"default_color": "0xFF6060"}
    })";

    for (std::size_t i = 0; i < 219; ++i) {
        char gunBuf[32];
        std::snprintf(gunBuf, sizeof(gunBuf), "gun_%03zu", i);
        std::string const gunName = gunBuf;
        source->files["data/ccrp/index/guns/" + gunName + ".json"] = nlohmann::json{
            {"name", "ccrp.gun." + gunName},
            {"data", "ccrp:rifle_data"},
            {"display", "ccrp:" + gunName + "_display"},
            {"type", "rifle"},
        }.dump();
        source->files["data/ccrp/tacz_tags/attachments/allow_attachments/" + gunName + ".json"] = R"(["ccrp:laser_peq15"])";

        if (i == 217) {
            // Non-string slot value is safely ignored -> nullopt.
            source->files["assets/ccrp/display/guns/" + gunName + "_display.json"] = R"({
                "model_type": "default",
                "model": "ccrp:gun/geo",
                "texture": "ccrp:gun/uv",
                "slot": 42
            })";
        } else if (i == 218) {
            // Invalid uppercase ResourceId in slot is safely ignored -> nullopt.
            source->files["assets/ccrp/display/guns/" + gunName + "_display.json"] = R"({
                "model_type": "default",
                "model": "ccrp:gun/geo",
                "texture": "ccrp:gun/uv",
                "slot": "BAD_NS:gun/slot/x"
            })";
        } else {
            source->files["assets/ccrp/display/guns/" + gunName + "_display.json"] = nlohmann::json{
                {"model_type", "default"},
                {"model", "ccrp:gun/geo"},
                {"texture", "ccrp:gun/uv"},
                {"slot", "ccrp:gun/slot/" + gunName},
            }.dump();
            source->files["assets/ccrp/textures/gun/slot/" + gunName + ".png"] = "png";
        }
    }
    source->files["data/ccrp/data/guns/rifle_data.json"] = R"({
        "ammo": "ccrp:ammo",
        "ammo_amount": 30,
        "bolt": "closed_bolt",
        "rpm": 600,
        "bullet": {"damage": 8},
        "reload": {"type": "magazine"},
        "fire_mode": ["semi"],
        "allow_attachment_types": ["laser"]
    })";

    pk::GunPackRegistry packs;
    std::vector<std::unique_ptr<pk::PackSource>> sources;
    sources.push_back(std::move(source));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    auto const rich = pk::buildAttachmentTooltip(packs, {"ccrp", "laser_peq15"}, "en_us");
    REQUIRE(rich.upperLines.size() == 5);
    REQUIRE(rich.lowerLines.size() == 1);
    CHECK(rich.lowerLines[0] == "§9§o§r§6CCRP§r§9§o Pack§r");
    REQUIRE(rich.supportedGuns.size() == 219);
    CHECK(rich.supportedGuns[0].icon == std::optional<std::string>("assets/ccrp/textures/gun/slot/gun_000.png"));
    CHECK(rich.supportedGuns[216].icon == std::optional<std::string>("assets/ccrp/textures/gun/slot/gun_216.png"));
    CHECK_FALSE(rich.supportedGuns[217].icon.has_value());
    CHECK_FALSE(rich.supportedGuns[218].icon.has_value());

    auto const grid = tip::computeAttachmentGridLayout(110.f, 10.f, rich.upperLines.size(), rich.lowerLines.size(), rich.supportedGuns.size());
    checkGridLayout(grid, {
        .contentWidth = 260.f,
        .contentHeight = 336.f,
        .bannerY = 55.f,
        .iconsY = 70.f,
        .lowerTextY = 326.f,
    });
    auto const box = tip::computeTooltipLayout(250.f, 180.f, grid.contentWidth, grid.contentHeight, 640.f, 360.f);
    CHECK(box.scale == 1.f);
    CHECK(box.boxW == 269.f);
    CHECK(box.boxH == 344.f);
}

} // TEST_SUITE("AttachmentGunIconGridTests")
