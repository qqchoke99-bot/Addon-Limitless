#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gun/WorkbenchCraft.h"
#include "model/GeoModel.h"
#include "model/WorkbenchRender.h"
#include "pack/CreativeCatalog.h"
#include "pack/GunPackLoader.h"
#include "pack/GunPackParser.h"
#include "pack/WorkbenchData.h"

using namespace tacz;
namespace wb = tacz::gun::workbench;

namespace {

class MemoryPack final : public pack::PackSource {
public:
    MemoryPack(std::string name, std::map<std::string, std::string> files)
        : mName(std::move(name)), mFiles(std::move(files)) {}

    [[nodiscard]] std::string const& name() const override { return mName; }

    [[nodiscard]] std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> out;
        for (auto const& [k, _] : mFiles) {
            if (k.starts_with(prefix)) out.push_back(k);
        }
        return out;
    }

    [[nodiscard]] std::optional<std::string> read(std::string_view path) const override {
        auto it = mFiles.find(std::string(path));
        if (it == mFiles.end()) return std::nullopt;
        return it->second;
    }

    [[nodiscard]] bool contains(std::string_view path) const override {
        return mFiles.contains(std::string(path));
    }

private:
    std::string                        mName;
    std::map<std::string, std::string> mFiles;
};

#ifdef TACZ_PROJECT_DIR
pack::GunPackRegistry const& defaultPack120() {
    static pack::GunPackRegistry packs = [] {
        pack::GunPackRegistry reg;
        std::error_code ec;
        auto const refBase = std::filesystem::canonical(std::filesystem::path(TACZ_PROJECT_DIR) / "_reference", ec);
        auto const root = (ec ? (std::filesystem::path(TACZ_PROJECT_DIR) / "_reference") : refBase)
                        / "TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
        std::vector<std::unique_ptr<pack::PackSource>> sources;
        sources.push_back(pack::openFolderPack(root));
        reg.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
        return reg;
    }();
    return packs;
}
#endif

} // namespace

TEST_CASE("Workbench: Forge/Fabric/native tag mapping and Java->Bedrock item remapping") {
    auto logs = wb::resolveTag("minecraft:logs");
    REQUIRE(logs.nativeTag);
    CHECK(*logs.nativeTag == "minecraft:logs");
    CHECK_FALSE(logs.items.empty());

    auto planks = wb::resolveTag("minecraft:planks");
    REQUIRE(planks.nativeTag);
    CHECK(*planks.nativeTag == "minecraft:planks");

    auto wool = wb::resolveTag("minecraft:wool");
    REQUIRE(wool.nativeTag);
    CHECK(*wool.nativeTag == "minecraft:wool");

    // All 16 default-pack Forge tags + 1.1.8 netherite_scrap + c:* aliases
    struct MappingCase {
        char const* tag;
        char const* expectedItem;
    };
    MappingCase const cases[] = {
        {"forge:ingots/iron", "minecraft:iron_ingot"},
        {"c:iron_ingots", "minecraft:iron_ingot"},
        {"forge:ingots/gold", "minecraft:gold_ingot"},
        {"forge:ingots/copper", "minecraft:copper_ingot"},
        {"forge:ingots/netherite", "minecraft:netherite_ingot"},
        {"forge:nuggets/iron", "minecraft:iron_nugget"},
        {"forge:gems/diamond", "minecraft:diamond"},
        {"forge:gems/amethyst", "minecraft:amethyst_shard"},
        {"forge:gems/lapis", "minecraft:lapis_lazuli"},
        {"forge:gems/quartz", "minecraft:quartz"},
        {"forge:dusts/redstone", "minecraft:redstone"},
        {"forge:dusts/glowstone", "minecraft:glowstone_dust"},
        {"forge:gunpowder", "minecraft:gunpowder"},
        {"forge:leather", "minecraft:leather"},
        {"forge:rods/blaze", "minecraft:blaze_rod"},
        {"forge:rods/wooden", "minecraft:stick"},
        {"forge:ores/netherite_scrap", "minecraft:ancient_debris"},
    };
    for (auto const& c : cases) {
        auto resolved = wb::resolveTag(c.tag);
        CHECK_FALSE(resolved.nativeTag.has_value());
        CHECK(std::find(resolved.items.begin(), resolved.items.end(), c.expectedItem) != resolved.items.end());
    }

    auto glass = wb::resolveTag("forge:glass");
    CHECK(glass.items.size() >= 18);
    CHECK(std::find(glass.items.begin(), glass.items.end(), "minecraft:glass") != glass.items.end());
    CHECK(std::find(glass.items.begin(), glass.items.end(), "minecraft:tinted_glass") != glass.items.end());
    CHECK(std::find(glass.items.begin(), glass.items.end(), "minecraft:blue_stained_glass") != glass.items.end());

    // Native tag matching vs fallback item matching
    pack::RecipeMaterial logMat{{{true, "minecraft:logs"}}, 4};
    CHECK(wb::matchesMaterial(logMat, "minecraft:pale_oak_log", [](std::string const& t) { return t == "minecraft:logs"; }));
    CHECK(wb::matchesMaterial(logMat, "minecraft:oak_log", [](std::string const&) { return false; }));
    CHECK_FALSE(wb::matchesMaterial(logMat, "minecraft:stone", [](std::string const&) { return false; }));

    // Multi-option material (array of item/tag)
    pack::RecipeMaterial multiMat{{{false, "minecraft:iron_ingot"}, {true, "forge:ingots/gold"}}, 2};
    CHECK(wb::matchesMaterial(multiMat, "minecraft:iron_ingot", [](auto const&) { return false; }));
    CHECK(wb::matchesMaterial(multiMat, "minecraft:gold_ingot", [](auto const&) { return false; }));
    CHECK_FALSE(wb::matchesMaterial(multiMat, "minecraft:diamond", [](auto const&) { return false; }));

    CHECK(wb::mapJavaItemToBedrock("minecraft:nether_quartz") == "minecraft:quartz");
    CHECK(wb::mapJavaItemToBedrock("iron_ingot") == "minecraft:iron_ingot");
}

TEST_CASE("Workbench: RecipeFilter whitelist, blacklist, regex, and multi-pack merge semantics") {
    auto f1 = pack::parseRecipeFilter(pack::parseJsonText(R"({
        "whitelist": ["^tacz:gun/.*$", "custom:special"],
        "blacklist": ["tacz:gun/test"]
    })"));
    CHECK(f1.contains(*pack::ResourceId::parse("tacz:gun/ak47")));
    CHECK(f1.contains(*pack::ResourceId::parse("custom:special")));
    CHECK_FALSE(f1.contains(*pack::ResourceId::parse("tacz:gun/test")));
    CHECK_FALSE(f1.contains(*pack::ResourceId::parse("tacz:ammo/9mm")));

    auto f2 = pack::parseRecipeFilter(pack::parseJsonText(R"({
        "whitelist": ["^tacz:ammo/.*$"],
        "blacklist": ["^tacz:gun/rpg.*$"]
    })"));
    f1.merge(f2);
    CHECK(f1.contains(*pack::ResourceId::parse("tacz:gun/ak47")));
    CHECK(f1.contains(*pack::ResourceId::parse("tacz:ammo/9mm")));
    CHECK_FALSE(f1.contains(*pack::ResourceId::parse("tacz:gun/rpg7")));
    CHECK_FALSE(f1.contains(*pack::ResourceId::parse("tacz:gun/test")));

    // Empty whitelist allows everything except blacklist
    auto open = pack::parseRecipeFilter(pack::parseJsonText(R"({"blacklist": ["tacz:blocked"]})"));
    CHECK(open.contains(*pack::ResourceId::parse("other:anything")));
    CHECK_FALSE(open.contains(*pack::ResourceId::parse("tacz:blocked")));

    // Multi-pack merge inside GunPackRegistry
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(std::make_unique<MemoryPack>("pack_a", std::map<std::string, std::string>{
        {"gunpack.meta.json", R"({"namespace":"tacz"})"},
        {"data/tacz/recipe_filters/default.json", R"({"whitelist":["^tacz:gun/.*$"],"blacklist":["tacz:gun/a"]})"},
    }));
    sources.push_back(std::make_unique<MemoryPack>("pack_b", std::map<std::string, std::string>{
        {"gunpack.meta.json", R"({"namespace":"extra"})"},
        {"data/tacz/recipe_filters/default.json", R"({"whitelist":["^extra:.*$"],"blacklist":["tacz:gun/b"]})"},
    }));
    pack::GunPackRegistry reg;
    reg.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    auto const* merged = reg.recipeFilter({"tacz", "default"});
    REQUIRE(merged != nullptr);
    CHECK(merged->contains(*pack::ResourceId::parse("tacz:gun/ak47")));
    CHECK(merged->contains(*pack::ResourceId::parse("extra:foo")));
    CHECK_FALSE(merged->contains(*pack::ResourceId::parse("tacz:gun/a")));
    CHECK_FALSE(merged->contains(*pack::ResourceId::parse("tacz:gun/b")));
}

TEST_CASE("Workbench: Two-phase overlapping-material deduction planner never double-counts") {
    // 1) Overlapping same item: material 0 needs 3 iron, material 1 needs 4 iron.
    //    Player only has 6 iron across two slots -> MUST FAIL!
    std::vector<wb::InventorySlotSummary> slots6{{0, 4}, {1, 2}};
    auto matchAll = [](size_t, size_t) { return true; };
    auto need34   = [](size_t m) { return m == 0 ? 3 : 4; };
    auto failPlan = wb::planMaterialDeduction(slots6, 2, matchAll, need34);
    CHECK_FALSE(failPlan.ok);
    CHECK(failPlan.steps.empty());

    // 2) Player has 7 iron across two slots (4 + 3) -> succeeds and deducts 4 from slot 0 and 3 from slot 1!
    std::vector<wb::InventorySlotSummary> slots7{{0, 4}, {1, 3}};
    auto okPlan = wb::planMaterialDeduction(slots7, 2, matchAll, need34);
    REQUIRE(okPlan.ok);
    REQUIRE(okPlan.steps.size() == 2);
    CHECK(okPlan.steps[0] == wb::DeductionStep{0, 4});
    CHECK(okPlan.steps[1] == wb::DeductionStep{1, 3});

    // 3) Asymmetric overlap: mat 0 accepts {iron|gold} (need 1), mat 1 accepts {iron} (need 1).
    //    Slot 0 has 1 iron, slot 1 has 1 gold -> MRV fallback reserves iron for mat 1 and gold for mat 0!
    std::vector<wb::InventorySlotSummary> asymSlots{{0, 1}, {1, 1}};
    auto asymMatch = [](size_t m, size_t s) { return m == 0 ? (s == 0 || s == 1) : (s == 0); };
    auto need1     = [](size_t) { return 1; };
    auto asymPlan  = wb::planMaterialDeduction(asymSlots, 2, asymMatch, need1);
    REQUIRE(asymPlan.ok);
    REQUIRE(asymPlan.steps.size() == 2);
    CHECK(asymPlan.steps[0] == wb::DeductionStep{0, 1});
    CHECK(asymPlan.steps[1] == wb::DeductionStep{1, 1});
}

TEST_CASE("Workbench: 2-block-wide cardinal orientation and wire packet round-trip") {
    CHECK(wb::cardinalFromYaw(0.f) == "north");
    CHECK(wb::cardinalFromYaw(90.f) == "east");
    CHECK(wb::cardinalFromYaw(180.f) == "south");
    CHECK(wb::cardinalFromYaw(-90.f) == "west");

    CHECK(wb::footToHeadOffset("north") == wb::GridOffset{-1, 0});
    CHECK(wb::footToHeadOffset("east") == wb::GridOffset{0, -1});
    CHECK(wb::footToHeadOffset("south") == wb::GridOffset{1, 0});
    CHECK(wb::footToHeadOffset("west") == wb::GridOffset{0, 1});

    wb::wire::OpenMsg openMsg{"tacz:gun_smith_table", 12, 64, -34, 7};
    CHECK(wb::wire::decodeOpen(wb::wire::encodeOpen(openMsg)) == openMsg);

    wb::wire::CraftRequestMsg reqMsg{"tacz:gun/ak47", 42};
    CHECK(wb::wire::decodeCraftRequest(wb::wire::encodeCraftRequest(reqMsg)) == reqMsg);

    wb::wire::CraftResultMsg resMsg{42, true, "ok"};
    CHECK(wb::wire::decodeCraftResult(wb::wire::encodeCraftResult(resMsg)) == resMsg);
}

TEST_CASE("Workbench: recipe sorting prioritizes tacz namespace, then other namespaces, sort asc, recipeId") {
    wb::RecipeSortKey tacz10{true, "tacz", 10, "tacz:gun/b"};
    wb::RecipeSortKey tacz20{true, "tacz", 20, "tacz:gun/a"};
    wb::RecipeSortKey alpha1{true, "alpha", 1, "alpha:gun/a"};
    wb::RecipeSortKey zeta1{true, "zeta", 1, "zeta:gun/a"};
    wb::RecipeSortKey tacz10a{true, "tacz", 10, "tacz:gun/a"};
    wb::RecipeSortKey invalid{false, {}, 0, "z:custom"};

    CHECK(wb::recipeSortLess(tacz10a, tacz10));
    CHECK(wb::recipeSortLess(tacz10, tacz20));
    CHECK(wb::recipeSortLess(tacz20, alpha1)); // tacz always before other namespaces
    CHECK(wb::recipeSortLess(alpha1, zeta1));
    CHECK(wb::recipeSortLess(zeta1, invalid)); // nullsLast
}

#ifdef TACZ_PROJECT_DIR
TEST_CASE("Workbench: TACZ-1.2.0 default pack loads 199 pack recipes + 1 built-in recipe, filters, blocks, pack_info, By Item In Hand, and crafted gun NBT") {
    auto const& packs = defaultPack120();

    // 1. Exact counts from TACZ-1.2.0 default pack + built-in tacz:misc/blood_strike_1 recipe
    CHECK(packs.recipes().size() == 200);
    CHECK(packs.recipeFilters().size() == 1);
    CHECK(packs.blocks().size() == 3);

    auto const* info = packs.packInfo("tacz");
    REQUIRE(info != nullptr);
    CHECK(info->name == "pack.tacz.tacz_default_gun.name");
    CHECK(info->version == "1.1.8");
    CHECK_FALSE(info->desc.empty());
    CHECK_FALSE(info->license.empty());
    CHECK_FALSE(info->authors.empty());
    CHECK_FALSE(info->date.empty());
    CHECK_FALSE(info->url.empty());

    auto const* defaultFilter = packs.recipeFilter({"tacz", "default"});
    REQUIRE(defaultFilter != nullptr);
    CHECK(defaultFilter->contains(*pack::ResourceId::parse("tacz:gun/ak47")));
    CHECK_FALSE(defaultFilter->contains(*pack::ResourceId::parse("tacz:test")));

    auto const* tableBlock = packs.block({"tacz", "gun_smith_table"});
    REQUIRE(tableBlock != nullptr);
    CHECK(tableBlock->data.filter == pack::ResourceId{"tacz", "default"});
    CHECK(tableBlock->data.tabs.size() == 9);

    // 2. MVP default (tableFilterEnabled=false): all 200 recipes appear on tacz:gun_smith_table
    //    across the 16 default tabs (including tacz:misc with built-in tacz:misc/blood_strike_1).
    wb::WorkbenchFilterOptions mvpOpts;
    mvpOpts.tableFilterEnabled = false;
    auto mvpTabs = wb::classifyWorkbenchRecipes(packs, {"tacz", "gun_smith_table"}, mvpOpts);
    size_t totalMvpRecipes = 0;
    bool hasAmmoTab = false, hasRifleTab = false, hasScopeTab = false;
    for (auto const& t : mvpTabs) {
        totalMvpRecipes += t.recipes.size();
        if (t.tab.id == pack::ResourceId{"tacz", "ammo"}) {
            hasAmmoTab = true;
            CHECK(t.recipes.size() == 25);
        }
        if (t.tab.id == pack::ResourceId{"tacz", "rifle"}) hasRifleTab = true;
        if (t.tab.id == pack::ResourceId{"tacz", "scope"}) hasScopeTab = true;
    }
    CHECK(totalMvpRecipes == 200);
    CHECK(hasAmmoTab);
    CHECK(hasRifleTab);
    CHECK(hasScopeTab);

    // Strict table filter mode on ammo_workbench only shows ammo sub-tabs (25 recipes)
    wb::WorkbenchFilterOptions strictOpts;
    strictOpts.tableFilterEnabled = true;
    auto ammoWbTabs = wb::classifyWorkbenchRecipes(packs, {"tacz", "ammo_workbench"}, strictOpts);
    size_t ammoWbTotal = 0;
    for (auto const& t : ammoWbTabs) ammoWbTotal += t.recipes.size();
    CHECK(ammoWbTotal == 25);

    // 3. By Item In Hand filtering
    // 3a) Holding AK47 (unfiltered mode) -> shows 7.62x39 ammo and AK47-compatible attachments, NO guns
    wb::WorkbenchFilterOptions handGunOpts;
    handGunOpts.tableFilterEnabled = false;
    handGunOpts.byHand             = true;
    handGunOpts.heldItem           = pack::ItemIdentity{pack::ItemKind::Gun, {"tacz", "ak47"}};
    auto handGunTabs = wb::classifyWorkbenchRecipes(packs, {"tacz", "gun_smith_table"}, handGunOpts);
    bool found762 = false, foundAnyAttachment = false, foundAnyGun = false;
    for (auto const& t : handGunTabs) {
        for (auto const* r : t.recipes) {
            if (r->result.kind == pack::RecipeResultKind::Gun) foundAnyGun = true;
            if (r->result.kind == pack::RecipeResultKind::Ammo && r->result.id == pack::ResourceId{"tacz", "762x39"}) found762 = true;
            if (r->result.kind == pack::RecipeResultKind::Attachment) foundAnyAttachment = true;
        }
    }
    CHECK(found762);
    CHECK(foundAnyAttachment);
    CHECK_FALSE(foundAnyGun);

    // 3b) Holding 7.62x39 ammo -> shows only guns using 7.62x39 (including ak47)
    wb::WorkbenchFilterOptions handAmmoOpts;
    handAmmoOpts.byHand   = true;
    handAmmoOpts.heldItem = pack::ItemIdentity{pack::ItemKind::Ammo, {"tacz", "762x39"}};
    auto handAmmoTabs = wb::classifyWorkbenchRecipes(packs, {"tacz", "gun_smith_table"}, handAmmoOpts);
    bool foundAk47 = false, foundNonGun = false;
    for (auto const& t : handAmmoTabs) {
        for (auto const* r : t.recipes) {
            if (r->result.kind != pack::RecipeResultKind::Gun) foundNonGun = true;
            if (r->result.id == pack::ResourceId{"tacz", "ak47"}) foundAk47 = true;
        }
    }
    CHECK(foundAk47);
    CHECK_FALSE(foundNonGun);

    // 3c) Holding scope_acog_ta31 attachment -> shows only guns that allow it
    wb::WorkbenchFilterOptions handAttOpts;
    handAttOpts.byHand   = true;
    handAttOpts.heldItem = pack::ItemIdentity{pack::ItemKind::Attachment, {"tacz", "scope_acog_ta31"}};
    auto handAttTabs = wb::classifyWorkbenchRecipes(packs, {"tacz", "gun_smith_table"}, handAttOpts);
    size_t compatGuns = 0;
    for (auto const& t : handAttTabs) {
        for (auto const* r : t.recipes) {
            CHECK(r->result.kind == pack::RecipeResultKind::Gun);
            ++compatGuns;
        }
    }
    CHECK(compatGuns > 0);

    // 4. Crafted gun NBT: ammo_count=0, HasBulletInBarrel=false, pre-installed attachments (ai_awp scope!)
    auto const* awpRecipe = packs.recipe({"tacz", "gun/ai_awp"});
    REQUIRE(awpRecipe != nullptr);
    auto const* awpGun = packs.gun({"tacz", "ai_awp"});
    REQUIRE(awpGun != nullptr);
    CHECK(awpRecipe->result.ammoCount == 0);
    REQUIRE(awpRecipe->result.attachments.contains("SCOPE"));
    CHECK(awpRecipe->result.attachments.at("SCOPE") == pack::ResourceId{"tacz", "scope_contender"});

    auto craftedTag = wb::craftedGunUserData({"tacz", "ai_awp"}, awpGun->data, awpRecipe->result, packs);
    CHECK(craftedTag.at("GunId") == "tacz:ai_awp");
    CHECK(craftedTag.at("GunCurrentAmmoCount") == 0);
    CHECK(craftedTag.at("HasBulletInBarrel") == false);
    REQUIRE(craftedTag.contains("AttachmentSCOPE"));
    CHECK(craftedTag.at("AttachmentSCOPE").at("tag").at("AttachmentId") == "tacz:scope_contender");
    CHECK(craftedTag.at("AttachmentSCOPE").at("Count") == 1);
    CHECK(craftedTag.at("AttachmentSCOPE").at("id") == "tacz:attachment");

    // 5. Verify static workbench BP/RP files were removed (registered via pure C++) and recipe remains
    auto root = std::filesystem::path(TACZ_PROJECT_DIR);
    CHECK_FALSE(std::filesystem::exists(root / "packs/behavior_packs/tacz_bp/blocks/gun_smith_table.json"));
    CHECK_FALSE(std::filesystem::exists(root / "packs/resource_packs/tacz_rp/models/blocks/gun_smith_table_foot.geo.json"));
    CHECK_FALSE(std::filesystem::exists(root / "packs/resource_packs/tacz_rp/models/blocks/gun_smith_table_head.geo.json"));
    CHECK_FALSE(std::filesystem::exists(root / "packs/resource_packs/tacz_rp/textures/blocks/gun_smith_table.png"));
    CHECK_FALSE(std::filesystem::exists(root / "packs/resource_packs/tacz_rp/textures/terrain_texture.json"));
    CHECK_FALSE(std::filesystem::exists(root / "packs/resource_packs/tacz_rp/blocks.json"));
    {
        std::ifstream f(root / "packs/behavior_packs/tacz_bp/recipes/gun_smith_table.json");
        REQUIRE(f.good());
        auto j = nlohmann::json::parse(f);
        auto const& r = j.at("minecraft:recipe_shaped");
        CHECK(r.at("result").at("item") == "tacz:gun_smith_table");
        CHECK(r.at("key").at("L").at("tag") == "minecraft:logs");
    }

    // 6. Verify display/blocks/*.json loaded from default pack
    CHECK(packs.blockDisplays().size() == 3);
    auto const* tableDisplay = packs.blockDisplay({"tacz", "gun_smith_table"});
    REQUIRE(tableDisplay != nullptr);
    CHECK(tableDisplay->model == pack::ResourceId{"tacz", "block/gun_smith_table"});
    CHECK(tableDisplay->texture == pack::ResourceId{"tacz", "block/uv/gun_smith_table"});
    REQUIRE(tableDisplay->transforms.contains("gui"));
    CHECK(tableDisplay->transforms.at("gui").rotation == std::array{15.f, -145.f, 0.f});
    CHECK(tableDisplay->transforms.at("gui").translation == std::array{-2.5f, -3.75f, 0.f});
    CHECK(tableDisplay->transforms.at("gui").scale == std::array{0.4f, 0.4f, 0.4f});

    // Rasterize real gun_smith_table GeoModel with an opaque synthetic 128x128 texture
    auto geoBytes = packs.readFile(pack::assetPath(tableDisplay->model, "geo_models", ".json"), pack::ResourceLookup::Direct);
    REQUIRE(geoBytes.has_value());
    auto geo = model::parseGeoModel(pack::parseJsonText(*geoBytes));
    auto verts = model::bake(geo, [](auto const&, auto const*) { return model::Visit::Draw; });
    CHECK_FALSE(verts.empty());
    std::vector<uint8_t> tex(128 * 128 * 4, 200);
    for (size_t i = 3; i < tex.size(); i += 4) tex[i] = 255;
    auto icon = model::workbench::rasterizeGuiIcon(
        verts,
        model::workbench::resolveDisplayTransform(*tableDisplay, "gui"),
        tex,
        128,
        128,
        128
    );
    CHECK(icon.width == 128);
    CHECK(icon.height == 128);
    REQUIRE(icon.rgba.size() == 128 * 128 * 4);
    size_t opaqueCount = 0;
    for (size_t i = 3; i < icon.rgba.size(); i += 4) {
        if (icon.rgba[i] == 255) ++opaqueCount;
    }
    CHECK(opaqueCount > 1000);
    CHECK(opaqueCount < 128 * 128);
    // 7. Verify built-in tacz:misc/blood_strike_1 recipe loads and survives defaultTableLimit=true
    auto const* painting = packs.recipe({"tacz", "misc/blood_strike_1"});
    REQUIRE(painting != nullptr);
    CHECK(painting->result.kind == pack::RecipeResultKind::Custom);
    CHECK(painting->result.id == pack::ResourceId{"minecraft", "painting"});
    REQUIRE(painting->materials.size() == 2);
    CHECK(painting->materials[0].count == 8);
    CHECK(painting->materials[1].count == 1);
    CHECK(wb::isRecipeAllowedOnTable(packs, {"tacz", "gun_smith_table"}, *painting, true));
    CHECK(wb::recipeResultFormattedName(packs, painting->result, "zh_cn") == "§eTaCZ × 血战突袭 联动纪念 - ETHAN");
    CHECK(wb::recipeResultDisplayName(packs, painting->result, "en_us") == "TaCZ x BloodStrike Collaboration - ETHAN");
}
#endif

TEST_CASE("Workbench: face offset, foot pos calculation, block orientation math, and CPU Z-buffer icon rasterizer") {
    CHECK(wb::offsetByFace(10, 64, -5, 0) == wb::GridPos{10, 63, -5});
    CHECK(wb::offsetByFace(10, 64, -5, 1) == wb::GridPos{10, 65, -5});
    CHECK(wb::offsetByFace(10, 64, -5, 2) == wb::GridPos{10, 64, -6});
    CHECK(wb::offsetByFace(10, 64, -5, 3) == wb::GridPos{10, 64, -4});
    CHECK(wb::offsetByFace(10, 64, -5, 4) == wb::GridPos{9, 64, -5});
    CHECK(wb::offsetByFace(10, 64, -5, 5) == wb::GridPos{11, 64, -5});

    CHECK(wb::workbenchFootPos(10, 64, -5, 1, true) == wb::GridPos{10, 64, -5});
    CHECK(wb::workbenchFootPos(10, 64, -5, 1, false) == wb::GridPos{10, 65, -5});

    // Block model transform aligns GeoModel head (+1, 1, 0) with footToHeadOffset(cardinal)
    for (std::string_view dir : {"north", "east", "south", "west"}) {
        auto const off = wb::footToHeadOffset(dir);
        auto const mat = model::workbench::blockModelTransform(dir);
        glm::vec3 const worldHead = glm::vec3(mat * glm::vec4(1.f, 1.f, 0.f, 1.f));
        CHECK(worldHead.x == doctest::Approx(0.5f + static_cast<float>(off.dx)).epsilon(1e-4f));
        CHECK(worldHead.y == doctest::Approx(0.5f).epsilon(1e-4f));
        CHECK(worldHead.z == doctest::Approx(0.5f + static_cast<float>(off.dz)).epsilon(1e-4f));
    }

    // BlockDisplay parser test
    auto parsed = pack::parseBlockDisplay(pack::parseJsonText(R"({
        "model": "tacz:block/test",
        "texture": "tacz:block/uv/test",
        "transforms": {
            "gui": {"rotation": [15, -145, 0], "translation": [-2.5, -3.75, 0], "scale": [0.4, 0.4, 0.4]}
        }
    })"));
    CHECK(parsed.model == pack::ResourceId{"tacz", "block/test"});
    CHECK(parsed.texture == pack::ResourceId{"tacz", "block/uv/test"});
    CHECK(parsed.transforms.at("gui").scale == std::array{0.4f, 0.4f, 0.4f});

    // CPU Z-buffer + alpha cutout test:
    // Back quad (green) at z = -0.2 (GeoModel y = 1.0, z = -0.2 -> after itemDisplayTransform z = -0.2)
    // Front quad (red with transparent center texel) at z = +0.2
    std::vector<model::Vertex> quads = {
        // Back quad (samples texel (0,0) = solid green)
        {{-0.4f, 0.6f, -0.2f}, {0.1f, 0.1f}, {0.f, 0.f, 1.f}},
        {{ 0.4f, 0.6f, -0.2f}, {0.1f, 0.1f}, {0.f, 0.f, 1.f}},
        {{ 0.4f, 1.4f, -0.2f}, {0.1f, 0.1f}, {0.f, 0.f, 1.f}},
        {{-0.4f, 1.4f, -0.2f}, {0.1f, 0.1f}, {0.f, 0.f, 1.f}},
        // Front quad (samples texel (1,0) = transparent alpha=0)
        {{-0.2f, 0.8f,  0.2f}, {0.9f, 0.1f}, {0.f, 0.f, 1.f}},
        {{ 0.2f, 0.8f,  0.2f}, {0.9f, 0.1f}, {0.f, 0.f, 1.f}},
        {{ 0.2f, 1.2f,  0.2f}, {0.9f, 0.1f}, {0.f, 0.f, 1.f}},
        {{-0.2f, 1.2f,  0.2f}, {0.9f, 0.1f}, {0.f, 0.f, 1.f}},
        // Front solid quad (samples texel (0,1) = solid red) on right side
        {{ 0.1f, 0.8f,  0.3f}, {0.1f, 0.9f}, {0.f, 0.f, 1.f}},
        {{ 0.3f, 0.8f,  0.3f}, {0.1f, 0.9f}, {0.f, 0.f, 1.f}},
        {{ 0.3f, 1.2f,  0.3f}, {0.1f, 0.9f}, {0.f, 0.f, 1.f}},
        {{ 0.1f, 1.2f,  0.3f}, {0.1f, 0.9f}, {0.f, 0.f, 1.f}},
    };
    // 2x2 texture: (0,0)=green opaque, (1,0)=transparent, (0,1)=red opaque, (1,1)=blue opaque
    std::vector<uint8_t> tex2x2 = {
        0, 255, 0, 255,   0, 0, 0, 0,
        255, 0, 0, 255,   0, 0, 255, 255,
    };
    pack::ItemTransform identityTr;
    auto icon = model::workbench::rasterizeGuiIcon(quads, identityTr, tex2x2, 2, 2, 128);
    REQUIRE(icon.rgba.size() == 128 * 128 * 4);
    // Center pixel (64,64) is covered by transparent front quad -> back green quad shows through
    size_t const center = (64 * 128 + 64) * 4;
    CHECK(icon.rgba[center + 0] == 0);
    CHECK(icon.rgba[center + 1] > 0);
    CHECK(icon.rgba[center + 3] == 255);
    // Note Rz(180) maps x=+0.2 -> x=-0.2 -> pixel x = (-0.2 + 0.5)*128 = 38 (left side!)
    size_t const frontRed = (64 * 128 + 38) * 4;
    CHECK(icon.rgba[frontRed + 0] > 0);
    CHECK(icon.rgba[frontRed + 1] == 0);
    CHECK(icon.rgba[frontRed + 3] == 255);
    // Corner pixel (0,0) is outside all quads -> transparent
    CHECK(icon.rgba[3] == 0);
}

TEST_CASE("Workbench: multi-block shapes, OpenMsg filter codec, underline parser, 3D preview, and creative group") {
    CHECK(wb::isWorkbenchBlockName("tacz:gun_smith_table"));
    CHECK(wb::isWorkbenchBlockName("tacz:workbench_a"));
    CHECK(wb::isWorkbenchBlockName("tacz:workbench_b"));
    CHECK(wb::isWorkbenchBlockName("tacz:workbench_c"));
    CHECK_FALSE(wb::isWorkbenchBlockName("minecraft:crafting_table"));

    CHECK(wb::workbenchShapeForBlockName("tacz:workbench_a") == wb::WorkbenchShape::OneByOne);
    CHECK(wb::workbenchShapeForBlockName("tacz:gun_smith_table") == wb::WorkbenchShape::TwoByOneHorizontal);
    CHECK(wb::workbenchShapeForBlockName("tacz:workbench_b") == wb::WorkbenchShape::TwoByOneHorizontal);
    CHECK(wb::workbenchShapeForBlockName("tacz:workbench_c") == wb::WorkbenchShape::OneByTwoVertical);

    CHECK(wb::defaultPackBlockIdForBlockName("tacz:workbench_a") == pack::ResourceId{"tacz", "ammo_workbench"});
    CHECK(wb::defaultPackBlockIdForBlockName("tacz:workbench_c") == pack::ResourceId{"tacz", "attachment_workbench"});
    CHECK(wb::defaultPackBlockIdForBlockName("tacz:gun_smith_table") == pack::ResourceId{"tacz", "gun_smith_table"});

    wb::wire::OpenMsg openFiltered{"tacz:ammo_workbench", 1, 64, 2, 11, true};
    wb::wire::OpenMsg openUnfiltered{"tacz:gun_smith_table", 1, 64, 2, 12, false};
    CHECK(wb::wire::decodeOpen(wb::wire::encodeOpen(openFiltered)) == openFiltered);
    CHECK(wb::wire::decodeOpen(wb::wire::encodeOpen(openUnfiltered)) == openUnfiltered);

    // Default options filter per table matching Java.
    wb::WorkbenchFilterOptions defaultOpts;
    CHECK(defaultOpts.tableFilterEnabled == true);

#ifdef TACZ_PROJECT_DIR
    auto const& packs = defaultPack120();
    auto const  gunTableTabs = wb::classifyWorkbenchRecipes(packs, {"tacz", "gun_smith_table"}, defaultOpts);
    auto const  ammoTableTabs = wb::classifyWorkbenchRecipes(packs, {"tacz", "ammo_workbench"}, defaultOpts);
    auto const  attTableTabs  = wb::classifyWorkbenchRecipes(packs, {"tacz", "attachment_workbench"}, defaultOpts);

    auto hasTab = [](std::vector<wb::ClassifiedTab> const& tabs, pack::ResourceId const& id) {
        return std::any_of(tabs.begin(), tabs.end(), [&](auto const& t) { return t.tab.id == id; });
    };
    CHECK_FALSE(hasTab(gunTableTabs, {"tacz", "ammo"}));
    CHECK_FALSE(hasTab(gunTableTabs, {"tacz", "scope"}));
    CHECK(hasTab(gunTableTabs, {"tacz", "pistol"}));
    CHECK(hasTab(ammoTableTabs, {"tacz", "ifp_rifle_cartridges"}));
    CHECK(hasTab(ammoTableTabs, {"tacz", "pd_cartridges"}));
    CHECK_FALSE(hasTab(ammoTableTabs, {"tacz", "pistol"}));
    CHECK(hasTab(attTableTabs, {"tacz", "scope"}));
    CHECK_FALSE(hasTab(attTableTabs, {"tacz", "pistol"}));

    auto const catalog = pack::buildCreativeCatalog(packs);
    CHECK(catalog.workbenchCount == 3);
    auto wbIt = std::find_if(catalog.groups.begin(), catalog.groups.end(), [](auto const& g) {
        return g.name == "itemGroup.name.tacz_workbench";
    });
    REQUIRE(wbIt != catalog.groups.end());
    CHECK(wbIt->items.size() == 3);
    CHECK(wbIt->items.front().itemName == "tacz:gun_smith_table");
    CHECK(wbIt->items.front().userData.at("BlockId") == "tacz:gun_smith_table");
#endif

    // Underline segment parser
    auto const segs = model::workbench::parseUnderlinedSegments("\xC2\xA7n\xE4\xBD\x9C\xE8\x80\x85\xC2\xA7r\xEF\xBC\x9A\xC2\xA7" "7TACZ");
    REQUIRE(segs.size() == 2);
    CHECK(segs[0].text == "\xE4\xBD\x9C\xE8\x80\x85");
    CHECK(segs[0].underlined == true);
    CHECK(segs[1].text == "\xEF\xBC\x9ATACZ");
    CHECK(segs[1].underlined == false);

    // Rotating 3D preview rasterizer produces non-empty output and changes across yaw angles.
    model::workbench::PreviewLayer layer;
    layer.texW = 2;
    layer.texH = 2;
    layer.rgba = {
        255, 255, 255, 255,  255, 0, 0, 255,
        0, 255, 0, 255,      0, 0, 255, 255,
    };
    layer.vertices = {
        {{-0.4f, -0.2f, 0.3f}, {0.1f, 0.1f}, {0.f, 0.f, 1.f}},
        {{ 0.4f, -0.2f, 0.3f}, {0.9f, 0.1f}, {0.f, 0.f, 1.f}},
        {{ 0.4f,  0.2f, 0.3f}, {0.9f, 0.9f}, {0.f, 0.f, 1.f}},
        {{-0.4f,  0.2f, 0.3f}, {0.1f, 0.9f}, {0.f, 0.f, 1.f}},
    };
    std::array<model::workbench::PreviewLayer, 1> layers{layer};
    auto const img0 = model::workbench::rasterizeModelPreview(layers, 64, 48, 40.f, 32.f, 24.f, 15.f, 0.f);
    auto const img1 = model::workbench::rasterizeModelPreview(layers, 64, 48, 40.f, 32.f, 24.f, 15.f, 90.f);
    REQUIRE(img0.rgba.size() == 64 * 48 * 4);
    CHECK(std::any_of(img0.rgba.begin(), img0.rgba.end(), [](uint8_t b) { return b != 0; }));
    CHECK(img0.rgba != img1.rgba);
}

TEST_CASE("Workbench: external URL validator accepts HTTP(S) URLs and rejects unsafe schemes") {
    CHECK(wb::trimExternalUrl("  https://example.com/pack  \n") == "https://example.com/pack");
    CHECK(wb::isSafeExternalHttpUrl("https://github.com/MCModderAnchor/TACZ"));
    CHECK(wb::isSafeExternalHttpUrl("  HTTP://Example.ORG:8080/docs?id=1#top  "));

    CHECK_FALSE(wb::isSafeExternalHttpUrl(""));
    CHECK_FALSE(wb::isSafeExternalHttpUrl("https://"));
    CHECK_FALSE(wb::isSafeExternalHttpUrl("https:///path"));
    CHECK_FALSE(wb::isSafeExternalHttpUrl("file:///C:/Windows/System32/calc.exe"));
    CHECK_FALSE(wb::isSafeExternalHttpUrl("javascript:alert(1)"));
    CHECK_FALSE(wb::isSafeExternalHttpUrl("https://example.com/with space"));
    CHECK_FALSE(wb::isSafeExternalHttpUrl("https://example.com/\"quote\""));
}

#ifdef TACZ_PROJECT_DIR
TEST_CASE("Workbench: recipe formatted names preserve color codes while display names strip them") {
    auto const& packs = defaultPack120();

    pack::ItemIdentity const timeless{pack::ItemKind::Gun, {"tacz", "timeless50"}};
    CHECK(pack::formattedItemName(packs, timeless, "zh_cn").find("\xC2\xA7" "6") != std::string::npos);
    CHECK(pack::itemName(packs, timeless, "zh_cn").find("\xC2\xA7") == std::string::npos);

    pack::ItemIdentity const ammo9mm{pack::ItemKind::Ammo, {"tacz", "9mm"}};
    CHECK(pack::formattedItemName(packs, ammo9mm, "zh_cn").find("\xC2\xA7" "a") != std::string::npos);
    CHECK(pack::itemName(packs, ammo9mm, "zh_cn").find("\xC2\xA7") == std::string::npos);

    pack::RecipeResult gunRes{pack::RecipeResultKind::Gun, {"tacz", "timeless50"}, 1};
    CHECK(wb::recipeResultFormattedName(packs, gunRes, "zh_cn").find("\xC2\xA7" "6") != std::string::npos);
    CHECK(wb::recipeResultDisplayName(packs, gunRes, "zh_cn").find("\xC2\xA7") == std::string::npos);

    pack::RecipeResult ammoRes{pack::RecipeResultKind::Ammo, {"tacz", "9mm"}, 30};
    CHECK(wb::recipeResultFormattedName(packs, ammoRes, "zh_cn").find("\xC2\xA7" "a") != std::string::npos);
    CHECK(wb::recipeResultDisplayName(packs, ammoRes, "zh_cn").find("\xC2\xA7") == std::string::npos);
}
#endif

TEST_CASE("Workbench: scrollingTextOffset matches Java ping-pong bounds and edge cases") {
    CHECK(wb::scrollingTextOffset(60.f, 72.f, 0.0) == 0.f);
    CHECK(wb::scrollingTextOffset(72.f, 72.f, 1.5) == 0.f);
    CHECK(wb::scrollingTextOffset(std::numeric_limits<float>::quiet_NaN(), 72.f, 0.5) == 0.f);
    CHECK(wb::scrollingTextOffset(120.f, std::numeric_limits<float>::infinity(), 0.5) == 0.f);

    float const overflow = 100.f - 72.f; // period = max(28 * 0.5, 3.0) = 14.0 s
    CHECK(wb::scrollingTextOffset(100.f, 72.f, 0.0) == doctest::Approx(overflow).epsilon(1e-4f));
    CHECK(wb::scrollingTextOffset(100.f, 72.f, 3.5) == doctest::Approx(overflow * 0.5f).epsilon(1e-4f));
    CHECK(wb::scrollingTextOffset(100.f, 72.f, 7.0) == doctest::Approx(0.f).epsilon(1e-4f));
    for (int ms = 0; ms <= 14000; ms += 250) {
        float const off = wb::scrollingTextOffset(100.f, 72.f, static_cast<double>(ms) / 1000.0);
        CHECK(off >= 0.f);
        CHECK(off <= overflow);
    }
}
