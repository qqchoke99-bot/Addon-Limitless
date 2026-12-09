#include <doctest/doctest.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numeric>
#include <ranges>
#include <set>
#include <string_view>
#include "pack/ItemTooltip.h"
#include "pack/BuiltinAssets.h"
#include "pack/GunPackParser.h"
#include "model/AmmoStorage.h"
#include "model/TooltipStyle.h"
using namespace tacz;
namespace {
pack::GunPackRegistry loadPack() {
    pack::GunPackRegistry packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    return packs;
}
auto const& registry() { static auto packs=loadPack(); return packs; }
pack::ItemIdentity ak{pack::ItemKind::Gun,{"tacz","ak47"}};
bool contains(pack::ItemTooltip const& t,std::string_view text) { return t.text().find(text)!=std::string::npos; }
}
TEST_CASE("Embedded generic tooltip translations are exact authorized source values") {
    auto const embeddedLangs = pack::builtinLanguages();
    CHECK(embeddedLangs.size() == 20);
    pack::GunPackRegistry emptyPacks;
    emptyPacks.load({}, [](auto const&) {}, [](auto const&) {});

    std::set<std::string> const refitScreenKeys{
        "gui.tacz.refit.title", "gui.tacz.refit.no_gun", "gui.tacz.refit.no_slots",
        "gui.tacz.refit.no_installable", "gui.tacz.refit.no_response", "gui.tacz.refit.unsupported",
        "gui.tacz.refit.refused", "gui.tacz.refit.stale", "gui.tacz.refit.error",
        "gui.tacz.refit.page_up", "gui.tacz.refit.page_down"
    };

    for (auto const& langEntry : embeddedLangs) {
        std::string const locale(langEntry.code);
        auto path = std::string("assets/tacz/lang/") + locale + ".json";
        auto embedded = pack::builtinAsset(path);
        REQUIRE(embedded);
        auto selected = pack::parseJsonText(std::string(*embedded));
        std::ifstream input(std::filesystem::path(TACZ_PROJECT_DIR) / "_reference/TACZ-1.2.0/src/main/resources" / path);
        REQUIRE(input.good());
        auto source = nlohmann::json::parse(input);
        REQUIRE(selected.size() >= 450);

        size_t javaCount = 0, refitScreenCount = 0;
        for (auto const& [key, value] : selected.items()) {
            CHECK(emptyPacks.localize(key, locale) == value.get<std::string>());
            if (!registry().languageOrigin(key, locale)) {
                CHECK(registry().localize(key, locale) == value.get<std::string>());
            }
            if (refitScreenKeys.count(key)) {
                ++refitScreenCount;
                CHECK_FALSE(value.get<std::string>().empty());
                continue;
            }
            if (key == "tooltip.tacz.attachment.more_guns") {
                CHECK(value == (locale == "en_us" ? "... and %s more guns" : "……另有 %s 把支持枪械"));
                continue;
            }
            ++javaCount;
            REQUIRE(source.contains(key));
            CHECK(value == source.at(key));
        }
        CHECK(javaCount == source.size());
        if (locale == "en_us" || locale == "zh_cn") {
            CHECK(refitScreenCount == refitScreenKeys.size());
        } else {
            CHECK(refitScreenCount == 0);
        }
    }

    CHECK(registry().localize("tooltip.tacz.gun.damage", "fr_FR") == "Dégâts: ");
    CHECK(registry().localize("tooltip.tacz.gun.damage", "ja_JP") == "ダメージ: ");
    CHECK(registry().localize("tooltip.tacz.gun.damage", "ru_RU") == "Урон: ");
    CHECK(registry().localize("tooltip.tacz.gun.damage", "zh_TW") == "傷害數值： ");
    CHECK(registry().localize("tooltip.tacz.gun.damage", "tr_TR") == "Hasar: ");
    CHECK(emptyPacks.localize("config.tacz.client.render.enable_tooltip_id", "ja_JP") == "TACZのIDの表示");
    CHECK(emptyPacks.localize("commands.tacz.reload.overwrite_on", "ja_JP") == "§a§l●§r 上書き設定が有効になったため、§6TACZ デフォルトパックの変更は全て§lリセット§6されました！");
    CHECK(emptyPacks.localize("commands.tacz.reload.overwrite_on", "ru_RU") == "§a§l●§r Автоматическое обновление стандартного пака включено. Обновления будут проверены при следующем запуске.");
    CHECK(registry().localize("tooltip.tacz.gun.damage", "xx_XX") == "Damage: ");
    CHECK(registry().packDisplayName(ak.id, "zh_CN") == "TAC Zero 默认枪械包");
    CHECK(registry().packDisplayName({"missing", "x"}, "zh_CN").empty());

    auto const rpTextsDir = std::filesystem::path(TACZ_PROJECT_DIR) / "packs/resource_packs/tacz_rp/texts";
    std::ifstream langListFile(rpTextsDir / "languages.json");
    REQUIRE(langListFile.good());
    auto const langList = nlohmann::json::parse(langListFile);
    REQUIRE(langList.is_array());
    CHECK(langList.size() == 16);

    auto readLangKeys = [](std::filesystem::path const& file) {
        std::set<std::string> keys;
        std::ifstream in(file);
        REQUIRE(in.good());
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty()) continue;
            auto eq = line.find('=');
            REQUIRE(eq != std::string::npos);
            keys.insert(line.substr(0, eq));
        }
        return keys;
    };
    auto const enRpKeys = readLangKeys(rpTextsDir / "en_US.lang");
    // 56 hand-written keys + the gun/ammo/attachment names copied in from the
    // default gun pack by scripts/gen_pack_lang.py.
    CHECK(enRpKeys.size() == 356);
    CHECK(enRpKeys.contains("tacz.gun.aa12.name"));
    CHECK(enRpKeys.contains("tacz.ammo.12g.name"));
    CHECK(enRpKeys.contains("tacz.attachment.ammo_mod_fmj.name"));
    CHECK(enRpKeys.contains("item.tacz:ammo_box.name"));
    CHECK(enRpKeys.contains("item.tacz:target_minecart.name"));
    CHECK_FALSE(enRpKeys.contains("commands.tacz.debug.on"));
    CHECK_FALSE(enRpKeys.contains("commands.tacz.debug.off"));
    CHECK(enRpKeys.contains("commands.tacz.debug.pegboard.no_guns"));
    CHECK(enRpKeys.contains("commands.tacz.debug.pegboard.blocked"));
    CHECK(enRpKeys.contains("commands.tacz.debug.pegboard.failed"));
    CHECK(enRpKeys.contains("commands.tacz.debug.pegboard.success"));
    CHECK(enRpKeys.contains("itemGroup.name.tacz_blocks"));
    CHECK(enRpKeys.contains("tile.tacz:target.name"));
    CHECK(enRpKeys.contains("tile.tacz:statue.name"));
    CHECK(enRpKeys.contains("tile.tacz:gun_pegboard.name"));
    CHECK(enRpKeys.contains("tile.tacz:glow_gun_pegboard.name"));
    CHECK(enRpKeys.contains("tile.tacz:gun_display_case.name"));
    CHECK(enRpKeys.contains("tile.tacz:ammo_storage.name"));
    CHECK(enRpKeys.contains("tile.tacz:ammo_storage_gold.name"));
    CHECK(enRpKeys.contains("tile.tacz:ammo_storage_diamond.name"));
    CHECK(enRpKeys.contains("message.tacz.target_minecart.hit"));
    CHECK(enRpKeys.contains("gui.tacz.interact_key.text.desc"));
    CHECK(enRpKeys.contains("gui.tacz.interact_key.text.gun_smith_table_filter"));
    CHECK(enRpKeys.contains("gui.tacz.interact_key.text.ammo_storage_pickup"));
    CHECK(enRpKeys.contains("gui.tacz.display_case.locked_hint"));
    CHECK(enRpKeys.contains("gui.tacz.display_case.unlocked_hint"));
    for (auto const& code : langList) {
        CHECK(readLangKeys(rpTextsDir / (code.get<std::string>() + ".lang")) == enRpKeys);
    }
}
TEST_CASE("Release manifests agree on 1.2.0-beta.1 and category identity stays language neutral") {
    auto root=std::filesystem::path(TACZ_PROJECT_DIR);
    // lip.toml is a flat line-oriented file here; a full TOML parser is not a test dependency.
    std::ifstream lipFile(root/"lip.toml");
    REQUIRE(lipFile.is_open());
    std::string lip((std::istreambuf_iterator<char>(lipFile)),std::istreambuf_iterator<char>());
    auto hasLine=[&](std::string_view line) {
        for (auto const& raw: std::views::split(lip,'\n')) {
            auto view=std::string_view(raw.begin(),raw.end());
            if (!view.empty() && view.back()=='\r') view.remove_suffix(1);
            if (view==line) return true;
        }
        return false;
    };
    REQUIRE(hasLine("version = \"1.2.0-beta.1\""));
    REQUIRE(hasLine("\"github.com/LiteLDev/LeviLamina\" = \">=26.60.12 <26.61.0\""));
    REQUIRE(hasLine("\"github.com/MRUIAW/UtilityRenderDistanceExpansion\" = \">=1.1.0 <2.0.0\""));
    // mcmod archives install to mods/<manifest.json name>/; the mod name is "tacz".
    std::ifstream modManifestFile(root/"manifest.json"); auto modManifest=nlohmann::json::parse(modManifestFile);
    CHECK(modManifest.at("name")=="${modName}");
    CHECK_FALSE(hasLine("type = \"zip\""));
    for (auto relative:{"packs/behavior_packs/tacz_bp/manifest.json","packs/resource_packs/tacz_rp/manifest.json"}) {
        std::ifstream file(root/relative); auto manifest=nlohmann::json::parse(file);
        // Bedrock pack manifests take numeric [major, minor, patch] only; the pre-release
        // tag lives in lip.toml / xmake.lua.
        CHECK(manifest.at("header").at("version")==nlohmann::json::array({1,2,0}));
        for (auto const& module:manifest.at("modules")) CHECK(module.at("version")==manifest.at("header").at("version"));
        if (manifest.contains("dependencies")) for (auto const& dependency:manifest.at("dependencies"))
            CHECK(dependency.at("version")==manifest.at("header").at("version"));
    }
    // The single source of truth in xmake.lua must match lip.toml.
    std::ifstream xmakeFile(root/"xmake.lua"); std::string xmake((std::istreambuf_iterator<char>(xmakeFile)),std::istreambuf_iterator<char>());
    CHECK(xmake.find("local tacz_version = \"1.2.0-beta.1\"")!=std::string::npos);
    CHECK_FALSE(std::filesystem::exists(root/"tooth.json"));
    auto tag=pack::itemUserData(ak,&registry().gun(ak.id)->data);
    CHECK_FALSE(tag.contains("display")); CHECK_FALSE(tag.contains("TaczAutoName"));
}
TEST_CASE("Gun titles are white, ammo retains translated formatting, and language uses full code") {
    CHECK(pack::stripFormatting("§e7.62x39 §l测试§r")=="7.62x39 测试");
    CHECK(pack::stripFormatting("中文§")=="中文§");
    CHECK(pack::stripFormatting("§中文§z§E测试")=="§中文§z测试");
    CHECK(pack::itemName(registry(),ak,"zh_CN")=="AKM 突击步枪");
    pack::ItemIdentity ammo{pack::ItemKind::Ammo,{"tacz","762x39"}};
    auto tooltip=pack::buildItemTooltip(registry(),ammo,"zh-CN");
    CHECK(tooltip.lines==std::vector<std::string>{"§r§f§e7.62x39mm 步枪弹§r","§9TAC | 弹药§r","§9§oTAC Zero 默认枪械包§r"});
    CHECK(pack::itemName(registry(),ammo,"en_US")=="7.62x39mm Bullet");
    auto custom=pack::buildItemTooltip(registry(),ak,"zh_CN",{},"My AK");
    CHECK(custom.lines.front()=="§r§fMy AK§r");

    pack::TooltipState scaled;
    scaled.damageMultiplier      = 2.0;
    scaled.armorIgnoreMultiplier = 1.5;
    scaled.headShotMultiplier    = 2.0;
    scaled.weightSpeedMultiplier = 0.03;
    scaled.refitKey              = "Alt+Z";
    auto scaledTip               = pack::buildItemTooltip(registry(), ak, "zh_CN", scaled);
    bool sawRefitAltZ            = false;
    bool sawScaledWeight         = false;
    for (auto const& l : scaledTip.lines) {
        if (l.find("Alt+Z") != std::string::npos) sawRefitAltZ = true;
        if (l.find("-%") == std::string::npos && l.find('-') != std::string::npos && l.find('%') != std::string::npos) {
            sawScaledWeight = true;
        }
    }
    CHECK(sawRefitAltZ);
    CHECK(sawScaledWeight);
}
TEST_CASE("AK47 dynamic tooltip order colours and Java default computations") {
    pack::TooltipState state; state.ammo=30; state.chamber=true; state.mode=pack::FireMode::Auto;
    auto tooltip=pack::buildItemTooltip(registry(),ak,"zh_CN",state);
    REQUIRE(tooltip.ammoIcon);
    CHECK(tooltip.ammoIcon->find("ammo/slot/762x39.png")!=std::string::npos);
    CHECK(tooltip.lines==std::vector<std::string>{
        "§r§fAKM 突击步枪§r",
        "§7从雨林到海湾，永远不会错过它的身影§r",
        std::string(pack::AmmoIconMarker)+"     §6§e7.62x39mm 步枪弹§r",
        "     §831/31§r",
        "§8经验等级：§50 (MAX)§r",
        "§8枪种：§b步枪§r",
        "§8伤害: §b9§r",
        "§625% 原版护甲穿透§r",
        "§6150% 爆头伤害§r",
        "§c移动速度：-5.2%§r",
        "§e§o<<< 在游戏内按下 Z 打开改装界面 >>>§r",
        "§9§oTAC Zero 默认枪械包§r",
        "§9步枪§r"});
    state.ammo=29;
    CHECK(contains(pack::buildItemTooltip(registry(),ak,"zh_CN",state),"30/31"));
    state.ammo=0; state.chamber=false;
    CHECK(contains(pack::buildItemTooltip(registry(),ak,"en_us",state),"0/30"));
    state.dummy=99;
    CHECK(contains(pack::buildItemTooltip(registry(),ak,"en_us",state),"0/30 (99)"));
}
TEST_CASE("Java HideFlags bits independently suppress their own tooltip sections") {
    std::vector<std::string> keys={"从雨林","7.62x39","经验等级","护甲穿透","按下 Z","默认枪械包"};
    for (unsigned bit=0;bit<6;++bit) {
        pack::TooltipState state; state.hideFlags=1u<<bit;
        auto t=pack::buildItemTooltip(registry(),ak,"zh_CN",state);
        for (unsigned other=0;other<6;++other) CHECK(contains(t,keys[other])==(other!=bit));
        CHECK(t.ammoIcon.has_value()==(bit!=1));
        CHECK(t.lines.front()=="§r§fAKM 突击步枪§r");
    }
    pack::TooltipState all; all.hideFlags=63;
    auto t=pack::buildItemTooltip(registry(),ak,"zh_CN",all);
    CHECK(t.lines==std::vector<std::string>{"§r§fAKM 突击步枪§r","§9步枪§r"});
    CHECK(pack::buildItemTooltip(registry(),ak,"zh_CN",pack::TooltipState{.hideFlags=128}).lines.size()==13);
}
TEST_CASE("Tooltip icon marker locates only the remembered complete ammo panel") {
    auto t=pack::buildItemTooltip(registry(),ak,"zh_CN"); auto built=t.text();
    CHECK(pack::tooltipAmmoIconLine(built,built)==2);
    CHECK(pack::tooltipAmmoIconLine("prefix\n"+built,built)==3);
    CHECK(pack::tooltipAmmoIconLine(built+"changed",built+"other")==2);
    CHECK_FALSE(pack::tooltipAmmoIconLine("Unrelated item",built));
    CHECK_FALSE(pack::tooltipAmmoIconLine(built,"No marker"));
    auto differentAmmo=built;
    auto pos=differentAmmo.find("7.62x39mm");
    REQUIRE(pos!=std::string::npos);
    differentAmmo.replace(pos,9,"9x19mm");
    CHECK_FALSE(pack::tooltipAmmoIconLine(built,differentAmmo));
}
TEST_CASE("Tooltip uses distance-first damage and mode adjustments like Java, not DPS") {
    // Registry entries are treated read-only in production; this isolated registry
    // lets the pure builder exercise data variants without changing installed packs.
    auto packs=loadPack(); auto gun=const_cast<pack::GunEntry*>(packs.gun(ak.id)); REQUIRE(gun);
    gun->data.bullet.damage=100;
    gun->data.fireModeAdjust[pack::FireMode::Burst]={.damage=2,.armorIgnore=2,.headShotMultiplier=.5};
    gun->data.bolt=pack::Bolt::OpenBolt;
    pack::TooltipState state; state.mode=pack::FireMode::Burst; state.ammo=30; state.chamber=true;
    auto t=pack::buildItemTooltip(packs,ak,"en_us",state);
    CHECK(contains(t,"Damage: §b11")); CHECK(contains(t,"§6100% Minecraft Armor Piercing"));
    CHECK(contains(t,"§6200% Headshot Damage")); CHECK(contains(t,"30/30"));
    gun->data.reload.type=pack::FeedType::Inventory;
    CHECK(contains(pack::buildItemTooltip(packs,ak,"en_us",state),"§eUse Inv. Ammo"));
    auto display=const_cast<pack::GunDisplay*>(packs.gunDisplay(*gun->index.display)); REQUIRE(display);
    gun->data.reload.type=pack::FeedType::Magazine; display->ammoPercent=true;
    state.ammo=15;
    CHECK(contains(pack::buildItemTooltip(packs,ak,"en_us",state),"50%"));
    gun->data.bullet.extraDamage.reset();
    t=pack::buildItemTooltip(packs,ak,"en_us",state);
    CHECK(contains(t,"Damage: §b102")); CHECK(contains(t,"§60% Minecraft Armor Piercing"));
    CHECK(contains(t,"§6100% Headshot Damage"));
}
TEST_CASE("Ammo splitting preserves every requested round at each per-ammo limit") {
    CHECK(pack::splitAmmo(120,60)==std::vector<int>{60,60});
    CHECK(pack::splitAmmo(121,60)==std::vector<int>{60,60,1});
    CHECK(pack::splitAmmo(13,6)==std::vector<int>{6,6,1});
    CHECK(pack::splitAmmo(0,60).empty()); CHECK(pack::splitAmmo(-1,60).empty());
    for (int limit:{1,6,48,60,64,25565}) for (int count=1;count<=2304;++count) {
        auto chunks=pack::splitAmmo(count,limit);
        CHECK(std::accumulate(chunks.begin(),chunks.end(),0)==count);
        CHECK(std::all_of(chunks.begin(),chunks.end(),[&](int n){return n>0 && n<=pack::ammoStackLimit(limit);}));
    }
}
TEST_CASE("Ammo merge ignores only marked auto names and retains all meaningful NBT") {
    nlohmann::json base={{"AmmoId","tacz:762x39"}};
    auto old=base; old["display"]={{"Name","§e7.62x39mm Bullet"}}; old["TaczAutoName"]="§e7.62x39mm Bullet";
    CHECK(pack::canonicalAmmoTag(old)==base);
    old["display"]["Lore"]={"custom lore"};
    CHECK(pack::canonicalAmmoTag(old)!=base);
    old["display"]["Name"]="Renamed";
    CHECK(pack::canonicalAmmoTag(old).at("display").at("Name")=="Renamed");
    auto unmarked=base; unmarked["display"]={{"Name","§e7.62x39mm Bullet"}};
    CHECK(pack::canonicalAmmoTag(unmarked)!=base);
    auto different=base; different["AmmoId"]="tacz:9mm";
    CHECK(pack::canonicalAmmoTag(different)!=base);
    CHECK(pack::mergeAmmoCount(59,10,60,true,true)==1);
    CHECK(pack::mergeAmmoCount(60,10,60,true,true)==0);
    CHECK(pack::mergeAmmoCount(64,10,60,true,true)==0);
    CHECK(pack::mergeAmmoCount(1,10,60,false,true)==0);
    CHECK(pack::mergeAmmoCount(1,10,60,true,false)==0);
}
TEST_CASE("Ammo insertion merges first, permits partial pickup, never overwrites unrelated slots") {
    auto plan=pack::planAmmoInsertion({{0,false},{50,true},{20,false},{60,true},{0,false}},120,60);
    CHECK(plan.additions==std::vector<int>{60,10,0,0,50}); CHECK(plan.remaining==0);
    plan=pack::planAmmoInsertion({{59,true},{60,true},{10,false}},60,60);
    CHECK(plan.additions==std::vector<int>{1,0,0}); CHECK(plan.remaining==59);
    plan=pack::planAmmoInsertion({{64,true},{60,true},{10,false}},60,60);
    CHECK(plan.additions==std::vector<int>{0,0,0}); CHECK(plan.remaining==60);
    CHECK(pack::planAmmoInsertion({},60,60).remaining==60);
    for (int limit:{1,6,48,60,64}) for (int n=0;n<=255;++n) for (int target=0;target<=65;++target) {
        auto slots=std::vector<pack::AmmoSlot>{{target,true},{limit,false},{0,false}};
        auto before=slots;
        auto p=pack::planAmmoInsertion(slots,n,limit);
        CHECK(std::accumulate(p.additions.begin(),p.additions.end(),p.remaining)==n);
        CHECK(p.additions[1]==0);
        CHECK(p.additions[0]<=std::max(0,limit-target));
        CHECK(p.additions[2]<=limit);
        CHECK(slots[0].count==before[0].count); // read-only prediction
    }
}
TEST_CASE("Dyed pegboard and ammo box tooltips gate hex color behind Lamium itemDetails") {
    pack::CustomBlockTooltipInput pegIn;
    pegIn.pegboardColor = 0xFF3366;
    auto pegZhDefault = pack::buildCustomBlockTooltipText(registry(), "tacz:gun_pegboard", "zh_CN", pegIn);
    REQUIRE(pegZhDefault.has_value());
    CHECK(pegZhDefault->find("§r§7§o已染色") != std::string::npos);
    CHECK_FALSE(pegZhDefault->ends_with("§r"));
    CHECK(pegZhDefault->find("#FF3366") == std::string::npos);

    auto pegEnDefault = pack::buildCustomBlockTooltipText(registry(), "tacz:gun_pegboard", "en_us", pegIn);
    REQUIRE(pegEnDefault.has_value());
    CHECK(pegEnDefault->find("§r§7§oDyed") != std::string::npos);
    CHECK_FALSE(pegEnDefault->ends_with("§r"));
    CHECK(pegEnDefault->find("#FF3366") == std::string::npos);

    pegIn.showAdvancedColorHex = true;
    auto pegAdv = pack::buildCustomBlockTooltipText(registry(), "tacz:gun_pegboard", "zh_CN", pegIn);
    REQUIRE(pegAdv.has_value());
    CHECK(pegAdv->find("Color: #FF3366") != std::string::npos);

    pack::AmmoBoxTooltipInput ironBox;
    ironBox.level     = 0;
    ironBox.ammoId    = pack::ResourceId{"tacz", "762x39"};
    ironBox.ammoCount = 120;
    ironBox.color     = 0x3C44AA;
    auto const ironRes = pack::buildAmmoBoxTooltip(registry(), "zh_CN", ironBox);
    REQUIRE(ironRes.ammoIcon.has_value());
    CHECK(ironRes.ammoIcon->find("ammo/slot/762x39.png") != std::string::npos);
    auto const& ironZh = ironRes.text;
    CHECK(ironZh.find("§r§f铁弹药盒§r") != std::string::npos);
    CHECK(ironZh.find(std::string(pack::AmmoIconMarker) + "     §r§6§e7.62x39mm 步枪弹§r") != std::string::npos);
    CHECK(ironZh.find("\n     §r§8数量：120§r") != std::string::npos);
    CHECK(ironZh.find("§r§7§o已染色") != std::string::npos);
    CHECK_FALSE(ironZh.ends_with("§r"));
    CHECK(ironZh.find("#3C44AA") == std::string::npos);

    // Ensure word-wrapping on later usage lines does not break AmmoIconMarker detection.
    std::string const wrappedDrawn = "header\n" + ironZh.substr(0, ironZh.rfind('\n')) + "\nwrapped_line_1\nwrapped_line_2";
    CHECK(pack::tooltipAmmoIconLines(wrappedDrawn, ironZh) == std::vector<int>{2});

    ironBox.showAdvancedColorHex = true;
    auto const ironEnAdv = pack::buildAmmoBoxTooltipText(registry(), "en_us", ironBox);
    CHECK(ironEnAdv.find("§r§fIron Ammo Box§r") != std::string::npos);
    CHECK(ironEnAdv.find("§r§8Count: 120§r") != std::string::npos);
    CHECK(ironEnAdv.find("Color: #3C44AA") != std::string::npos);

    pack::AmmoBoxTooltipInput goldBox;
    goldBox.level = 1;
    CHECK(pack::buildAmmoBoxTooltipText(registry(), "en_us", goldBox).find("§r§eGold Ammo Box§r") != std::string::npos);

    pack::AmmoBoxTooltipInput diamondBox;
    diamondBox.level = 2;
    CHECK(pack::buildAmmoBoxTooltipText(registry(), "en_us", diamondBox).find("§r§bDiamond Ammo Box§r") != std::string::npos);

    pack::AmmoBoxTooltipInput creativeBox;
    creativeBox.creative = true;
    creativeBox.ammoId   = pack::ResourceId{"tacz", "762x39"};
    auto const creatText = pack::buildAmmoBoxTooltipText(registry(), "en_us", creativeBox);
    CHECK(creatText.find("§r§5Creative Ammo Box§r") != std::string::npos);
    CHECK(creatText.find("§r§8∞§r") != std::string::npos);
    CHECK(creatText.find("§r§e") != std::string::npos);

    pack::AmmoBoxTooltipInput allCreativeBox;
    allCreativeBox.allTypeCreative = true;
    auto const allCreatText = pack::buildAmmoBoxTooltipText(registry(), "zh_CN", allCreativeBox);
    CHECK(allCreatText.find("§r§5全类型创造弹药盒§r") != std::string::npos);
    CHECK(allCreatText.find("§r§6可以直接提供无限量的全类型弹药") != std::string::npos);
    CHECK_FALSE(allCreatText.ends_with("§r"));

    std::vector<std::string> const loreData{"(+DATA)"};
    ironBox.lore = loreData;
    auto const ironLore = pack::buildAmmoBoxTooltipText(registry(), "en_us", ironBox);
    CHECK(ironLore.find("\n§r§5§o(+DATA)") != std::string::npos);
    CHECK_FALSE(ironLore.ends_with("§r"));
}
TEST_CASE("AmmoStorage multi-icon tooltip and tooltipAmmoIconLines match Java layout and (+DATA) lore") {
    model::ammostorage::AmmoStorageState state;
    state.capacityStacks = model::ammostorage::GoldCapacityStacks;
    int id = 1;
    for (char const* ammo : {"tacz:762x39", "tacz:9mm", "tacz:556x45", "tacz:12g", "tacz:45acp", "tacz:50bmg", "tacz:308"}) {
        model::ammostorage::AmmoStorageEntry entry;
        entry.id         = id;
        entry.key.ammoId = ammo;
        entry.count      = id * 64;
        entry.sort       = id;
        state.entries.push_back(std::move(entry));
        ++id;
    }
    std::string const encoded = model::ammostorage::encodeJson(state);

    std::vector<std::string> const loreData{"(+DATA)"};
    pack::CustomBlockTooltipInput in;
    in.ammoStorageJson = encoded;
    in.lore            = loreData;

    auto resZh = pack::buildCustomBlockTooltip(registry(), "tacz:ammo_storage_gold", "zh_CN", in);
    REQUIRE(resZh.has_value());
    CHECK(resZh->ammoIcons.size() == 5);
    CHECK(resZh->ammoIcons[0].find("ammo/slot/762x39.png") != std::string::npos);
    CHECK(resZh->ammoIcons[1].find("ammo/slot/9mm.png") != std::string::npos);
    CHECK(resZh->text.find(std::string(pack::AmmoIconMarker) + "     §r§6§e7.62x39mm 步枪弹") != std::string::npos);
    CHECK(resZh->text.find("\n     §r§8数量：64") != std::string::npos);
    CHECK(resZh->text.find("\n§r§7§o还有 2 个...") != std::string::npos);
    CHECK(resZh->text.find("\n§r§5§o(+DATA)") != std::string::npos);
    CHECK_FALSE(resZh->text.ends_with("§r"));

    auto const lines = pack::tooltipAmmoIconLines(resZh->text, resZh->text);
    CHECK(lines == std::vector<int>{3, 5, 7, 9, 11});
    CHECK(pack::tooltipAmmoIconLines("header\n" + resZh->text + "\nfooter", resZh->text) == std::vector<int>{4, 6, 8, 10, 12});
    CHECK(pack::tooltipAmmoIconLines("unrelated", resZh->text).empty());

    auto resEn = pack::buildCustomBlockTooltip(registry(), "tacz:ammo_storage", "en_us", in);
    REQUIRE(resEn.has_value());
    CHECK(resEn->ammoIcons.size() == 5);
    CHECK(resEn->text.find("\n     §r§8Count: 64") != std::string::npos);
    CHECK(resEn->text.find("\n§r§7§oand 2 more...") != std::string::npos);
    CHECK(resEn->text.find("\n§r§5§o(+DATA)") != std::string::npos);
    CHECK_FALSE(resEn->text.ends_with("§r"));
}
TEST_CASE("Java-style RichTooltip section gaps and layout metrics") {
    // 1. Gun tooltip: Title(0), Desc(+4), Ammo(+4, indent=20, icon offsetY=0), Count(0, indent=20), Base(+4,0,0), Extra(+4,0,0), Upgrade(+4), Pack(+4), Footer(+2)
    pack::TooltipState state;
    state.ammo    = 30;
    state.chamber = true;
    state.mode    = pack::FireMode::Auto;
    auto gunTip   = pack::buildItemTooltip(registry(), ak, "zh_CN", state);
    REQUIRE(gunTip.rich.lines.size() == 13);
    REQUIRE(gunTip.rich.icons.size() == 1);
    CHECK(gunTip.rich.lines[0].gapBefore == 0.f);
    CHECK(gunTip.rich.lines[1].gapBefore == 4.f); // GuiGraphics +2 + ClientGunTooltip +2
    CHECK(gunTip.rich.lines[2].gapBefore == 4.f); // ammo name
    CHECK(gunTip.rich.lines[2].indentX == 20.f);
    CHECK(gunTip.rich.lines[2].text.find(pack::AmmoIconMarker) == std::string::npos);
    CHECK(gunTip.rich.lines[3].gapBefore == 0.f); // ammo count
    CHECK(gunTip.rich.lines[3].indentX == 20.f);
    CHECK(gunTip.rich.lines[4].gapBefore == 4.f); // base info start
    CHECK(gunTip.rich.lines[5].gapBefore == 0.f);
    CHECK(gunTip.rich.lines[6].gapBefore == 0.f);
    CHECK(gunTip.rich.lines[7].gapBefore == 4.f); // extra damage start
    CHECK(gunTip.rich.lines[8].gapBefore == 0.f);
    CHECK(gunTip.rich.lines[9].gapBefore == 0.f);
    CHECK(gunTip.rich.lines[10].gapBefore == 4.f); // upgrades tip
    CHECK(gunTip.rich.lines[11].gapBefore == 4.f); // pack info
    CHECK(gunTip.rich.lines[12].gapBefore == 2.f); // creative type footer
    CHECK(gunTip.rich.icons[0].anchorLine == 2);
    CHECK(gunTip.rich.icons[0].offsetY == 0.f);
    CHECK(gunTip.rich.icons[0].size == 16.f);

    // 2. AmmoBox tooltip: Title(0), Ammo(+6, indent=20, icon offsetY=1), Count(+1), Usage(+3, 0), Dyed(+4)
    pack::AmmoBoxTooltipInput boxIn;
    boxIn.level     = 1;
    boxIn.ammoId    = pack::ResourceId{"tacz", "762x39"};
    boxIn.ammoCount = 64;
    boxIn.color     = 0xFF0000;
    auto boxTip     = pack::buildAmmoBoxTooltip(registry(), "en_us", boxIn);
    REQUIRE(boxTip.rich.lines.size() == 6);
    REQUIRE(boxTip.rich.icons.size() == 1);
    CHECK(boxTip.rich.lines[0].gapBefore == 0.f);
    CHECK(boxTip.rich.lines[1].gapBefore == 6.f);
    CHECK(boxTip.rich.lines[1].indentX == 20.f);
    CHECK(boxTip.rich.lines[2].gapBefore == 1.f);
    CHECK(boxTip.rich.lines[3].gapBefore == 3.f);
    CHECK(boxTip.rich.lines[4].gapBefore == 0.f);
    CHECK(boxTip.rich.lines[5].gapBefore == 4.f);
    CHECK(boxTip.rich.icons[0].anchorLine == 1);
    CHECK(boxTip.rich.icons[0].offsetY == 1.f);

    // 3. AmmoStorage block item: entry0 +4, entryN +7, count +1, icon offsetY=1, and "and N more..." +3
    model::ammostorage::AmmoStorageState asState;
    asState.capacityStacks = model::ammostorage::GoldCapacityStacks;
    for (int idx = 0; idx < 6; ++idx) {
        model::ammostorage::AmmoStorageEntry e;
        e.id               = idx + 1;
        e.key.ammoId       = "tacz:762x39";
        e.key.userDataJson = "{\"v\":" + std::to_string(idx) + "}";
        e.count            = 60;
        e.sort             = idx;
        asState.entries.push_back(std::move(e));
    }
    auto const asJson = model::ammostorage::encodeJson(asState);
    pack::CustomBlockTooltipInput asIn;
    asIn.ammoStorageJson = asJson;
    auto asTip           = pack::buildCustomBlockTooltip(registry(), "tacz:ammo_storage_gold", "en_us", asIn);
    REQUIRE(asTip.has_value());
    REQUIRE(asTip->rich.lines.size() == 14); // 1 title + 2 desc + 5*2 entries + 1 "more"
    REQUIRE(asTip->rich.icons.size() == 5);
    CHECK(asTip->rich.lines[1].gapBefore == 2.f);
    CHECK(asTip->rich.lines[3].gapBefore == 4.f);
    CHECK(asTip->rich.lines[4].gapBefore == 1.f);
    CHECK(asTip->rich.lines[5].gapBefore == 7.f);
    CHECK(asTip->rich.lines[6].gapBefore == 1.f);
    CHECK(asTip->rich.lines[13].gapBefore == 3.f);
    CHECK(asTip->rich.icons[0].offsetY == 1.f);
    CHECK(asTip->rich.icons[4].anchorLine == 11);

    // 4. Pack workbench block rich tooltip (+2 title gap, +6 footer gap)
    auto wbTip = pack::buildPackBlockRichTooltip(registry(), {"tacz", "gun_smith_table"}, "en_us");
    REQUIRE(wbTip.lines.size() >= 2);
    CHECK(wbTip.lines[0].gapBefore == 0.f);
    CHECK(wbTip.lines[1].gapBefore == 2.f);
    CHECK(wbTip.lines.back().gapBefore == 6.f);

    // 5. TooltipStyle computeRichTooltipMetrics accumulates gaps, indents, and icon extent
    std::array<tacz::model::tooltip::RichLineSpec, 3> const specs{{
        {50.f, 0.f, 0.f},
        {40.f, 4.f, 20.f},
        {30.f, 0.f, 20.f},
    }};
    std::array<tacz::model::tooltip::RichIconSpec, 1> const icons{{
        {1, 0.f, 2.f, 16.f},
    }};
    auto const metrics = tacz::model::tooltip::computeRichTooltipMetrics(specs, icons, 10.f);
    CHECK(metrics.contentWidth == 60.f);
    CHECK(metrics.lineY == std::vector<float>{0.f, 14.f, 24.f});
    CHECK(metrics.contentHeight == 34.f);
}

TEST_CASE("Scope trait tooltip lines include rangefinder, fire control, thermal, and ammo counter") {
    auto const root = std::filesystem::path(TACZ_PROJECT_DIR);
    auto const pack120Dir = root / "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
    REQUIRE(std::filesystem::exists(pack120Dir));

    pack::GunPackRegistry packs120;
    std::vector<std::unique_ptr<pack::PackSource>> sources120;
    sources120.push_back(pack::openFolderPack(pack120Dir));
    packs120.load(std::move(sources120), [](auto const&) {}, [](auto const&) {});

    auto const xm157 = pack::buildAttachmentTooltip(packs120, {"tacz", "scope_xm157"}, "zh_cn", {}, {}, {}, false);
    auto const xm157Joined = pack::ItemTooltip{xm157.textLines(false), std::nullopt}.text();
    CHECK(xm157Joined.find("§b+ 测距§r") != std::string::npos);
    CHECK(xm157Joined.find("§b+ 火控§r") != std::string::npos);

    auto const xm157En = pack::buildAttachmentTooltip(packs120, {"tacz", "scope_xm157"}, "en_us", {}, {}, {}, false);
    auto const xm157EnJoined = pack::ItemTooltip{xm157En.textLines(false), std::nullopt}.text();
    CHECK(xm157EnJoined.find("§b+ Rangefinder§r") != std::string::npos);
    CHECK(xm157EnJoined.find("§b+ Fire Control§r") != std::string::npos);

    struct InMemPack final : pack::PackSource {
        std::string                        packName = "mem-scope";
        std::map<std::string, std::string> files;
        std::string const&                 name() const override { return packName; }
        std::vector<std::string>           list(std::string_view prefix) const override {
            std::vector<std::string> out;
            for (auto const& [k, _] : files) {
                if (k.starts_with(prefix)) out.push_back(k);
            }
            return out;
        }
        std::optional<std::string> read(std::string_view p) const override {
            if (auto it = files.find(std::string(p)); it != files.end()) return it->second;
            return std::nullopt;
        }
    };
    auto mem = std::make_unique<InMemPack>();
    mem->files["gunpack.meta.json"] = R"({"namespace":"tscope","dependencies":{}})";
    mem->files["data/tscope/index/attachments/thermal_scope.json"] = R"({
        "name": "Thermal Test",
        "type": "scope",
        "display": "tscope:thermal_scope_display",
        "data": "tscope:thermal_scope_data"
    })";
    mem->files["data/tscope/data/attachments/thermal_scope_data.json"] = R"({"weight": 0.5})";
    mem->files["assets/tscope/display/attachments/thermal_scope_display.json"] = R"({
        "zoom": [2.0],
        "scope": true,
        "scope_lens": { "vision_mode": "thermal_white_hot" },
        "text_show": {
            "ammo_node": {
                "scale": 0.1,
                "text": "AMMO %ammo_count%"
            }
        }
    })";
    pack::GunPackRegistry memPacks;
    std::vector<std::unique_ptr<pack::PackSource>> memSources;
    memSources.push_back(std::move(mem));
    memPacks.load(std::move(memSources), [](auto const&) {}, [](auto const&) {});

    auto const tTip = pack::buildAttachmentTooltip(memPacks, {"tscope", "thermal_scope"}, "en_us", {}, {}, {}, false);
    auto const tJoined = pack::ItemTooltip{tTip.textLines(false), std::nullopt}.text();
    CHECK(tJoined.find("§b+ White Hot Thermal Imaging§r") != std::string::npos);
    CHECK(tJoined.find("§b+ Ammo Counter§r") != std::string::npos);
}

TEST_CASE("matchTooltipPrefix handles normalized resets, trailing Bedrock/Lamium lines, and mismatches") {
    std::string const cached = "§r§fHK-416A5§r\n§7Desc§r\n§9TAC Zero§r";
    auto const exact = pack::matchTooltipPrefix(cached, cached);
    REQUIRE(exact.has_value());
    CHECK(exact->empty());

    auto const strippedEnd = pack::matchTooltipPrefix("§fHK-416A5§r\n§7Desc§r\n§9TAC Zero", cached);
    REQUIRE(strippedEnd.has_value());
    CHECK(strippedEnd->empty());

    auto const withExtra = pack::matchTooltipPrefix(
        "§fHK-416A5§r\n§7Desc§r\n§9TAC Zero§r\n§8tacz:hk416d§r\n§8NBT: 3 tag(s)",
        cached
    );
    REQUIRE(withExtra.has_value());
    CHECK(*withExtra == std::vector<std::string>{"§8tacz:hk416d§r", "§8NBT: 3 tag(s)"});

    CHECK_FALSE(pack::matchTooltipPrefix("§fHK-416A5§r\n§7Desc§r\n§9TAC ZeroExtra", cached).has_value());
    CHECK_FALSE(pack::matchTooltipPrefix("§fOther Gun§r", cached).has_value());
}

TEST_CASE("Boolean ignite, omitted damage_style default, and non-positive weightSpeedMultiplier tooltips work") {
    struct LocalPack : pack::PackSource {
        std::string                        label = "mem";
        std::map<std::string, std::string> files;
        std::string const&                 name() const override { return label; }
        std::vector<std::string>           list(std::string_view prefix) const override {
            std::vector<std::string> out;
            for (auto const& [k, _] : files) {
                if (k.starts_with(prefix)) out.push_back(k);
            }
            return out;
        }
        std::optional<std::string> read(std::string_view p) const override {
            if (auto it = files.find(std::string(p)); it != files.end()) return it->second;
            return std::nullopt;
        }
    };
    auto mem = std::make_unique<LocalPack>();
    mem->files["gunpack.meta.json"] = R"({"namespace":"tmod","dependencies":{}})";
    mem->files["data/tmod/index/attachments/incendiary_tip.json"] = R"({
        "name": "Incendiary",
        "type": "muzzle",
        "data": "tmod:incendiary_data"
    })";
    mem->files["data/tmod/data/attachments/incendiary_data.json"] = R"({"ignite": true})";
    mem->files["data/tmod/index/guns/test_shotgun.json"] = R"({
        "name": "Shotgun",
        "type": "shotgun",
        "data": "tmod:test_shotgun_data",
        "display": "tmod:test_shotgun_display"
    })";
    mem->files["data/tmod/data/guns/test_shotgun_data.json"] = R"({
        "ammo": "tmod:buckshot",
        "rpm": 120,
        "bullet": { "damage": 24, "bullet_amount": 6 },
        "fire_mode": ["semi"],
        "reload": { "type": "magazine", "feed": {"empty": 1.0, "tactical": 1.0}, "cooldown": {"empty": 1.2, "tactical": 1.2} }
    })";
    mem->files["data/tmod/index/ammo/buckshot.json"] = R"({"name":"Buckshot"})";
    mem->files["assets/tmod/display/guns/test_shotgun_display.json"] = R"({})";
    pack::GunPackRegistry packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(std::move(mem));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    auto const att = pack::buildAttachmentTooltip(packs, {"tmod", "incendiary_tip"}, "en_us", {}, {}, {}, false);
    auto const attJoined = pack::ItemTooltip{att.textLines(false), std::nullopt}.text();
    CHECK(attJoined.find("Ignite") != std::string::npos);

    pack::TooltipState stZero;
    stZero.weightSpeedMultiplier = 0.0;
    auto const gunZero = pack::buildItemTooltip(packs, {pack::ItemKind::Gun, {"tmod", "test_shotgun"}}, "en_us", stZero);
    auto const gunZeroText = gunZero.text();
    CHECK(gunZeroText.find("4x6") != std::string::npos);
    CHECK(gunZeroText.find("Speed:") == std::string::npos);
}
