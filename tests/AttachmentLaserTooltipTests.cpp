#include <doctest/doctest.h>
#include <filesystem>
#include <set>
#include "pack/ItemTooltip.h"
using namespace tacz;
namespace {
auto laserPacks() {
    pack::GunPackRegistry packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_PROJECT_DIR)/
        "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun"));
    packs.load(std::move(sources),[](auto const&){},[](auto const&){}); return packs;
}
pack::ItemIdentity peq{pack::ItemKind::Attachment,{"tacz","laser_peq15"}};
pack::ItemIdentity ta31{pack::ItemKind::Attachment,{"tacz","scope_acog_ta31"}};
std::optional<size_t> indexOf(pack::ItemTooltip const& tooltip,std::string_view part) {
    for (size_t i=0;i<tooltip.lines.size();++i) if (tooltip.lines[i].find(part)!=std::string::npos) return i;
    return std::nullopt;
}
bool hasLaserLine(pack::ItemTooltip const& tooltip) { return indexOf(tooltip,"镭射颜色").has_value(); }
}
TEST_CASE("laser_peq15 tooltip lists the laser colour first, then Java's modifier lines in order") {
    auto packs=laserPacks();
    auto tooltip=pack::buildItemTooltip(packs,peq,"zh_cn");
    REQUIRE(tooltip.lines.size()==8);
    CHECK(tooltip.lines[0].find("laser_peq15")!=std::string::npos); // the default pack has no zh_cn name for it
    CHECK(tooltip.lines[1]=="§c镭射颜色: #FF6060§r");
    CHECK(tooltip.lines[2]=="§a- 开镜时间§r");
    CHECK(tooltip.lines[3]=="§a+ 瞄准精度§r");
    CHECK(tooltip.lines[4]=="§a+ 潜行射击精度§r");
    CHECK(tooltip.lines[5]=="§c+ 重量§r");
    CHECK(tooltip.lines[6]=="§7按下 [Shift] 键查看支持枪械§r");
    CHECK(tooltip.lines[7].starts_with("§9§o"));
    CHECK(pack::buildItemTooltip(packs,peq,"en_us").lines[1]=="§cLaser Color: #FF6060§r");
}
TEST_CASE("A stored laser colour overrides the display default and is written as masked upper-case hex") {
    auto packs=laserPacks();
    struct Row { int color; std::string hex,legacy; };
    for (auto const& row:std::vector<Row>{
        {0x00FF00,"#00FF00","§2"},{0xFF0000,"#FF0000","§4"},{0x0000FF,"#0000FF","§9"},
        {0xABCDEF,"#ABCDEF","§7"},{0x000001,"#000001","§8"},{0xFF6060,"#FF6060","§c"},
        {static_cast<int>(0xFF123456u),"#123456","§8"}, // slider colours carry an opaque high byte
        {static_cast<int>(0x7FFFFFFFu),"#FFFFFF","§f"},{-1,"#FFFFFF","§f"}}) {
        CAPTURE(row.hex);
        pack::TooltipState state; state.laserColor=row.color;
        auto tooltip=pack::buildItemTooltip(packs,peq,"zh_cn",state);
        CHECK(tooltip.lines[1]==row.legacy+"镭射颜色: "+row.hex+"§r");
        if (row.hex!="#FF6060") CHECK(tooltip.text().find("#FF6060")==std::string::npos);
        CHECK(tooltip.lines.size()==8);
    }
}
TEST_CASE("Laser colour line falls back to the display config and parses its default colour") {
    auto packs=laserPacks();
    auto entry=packs.attachment(peq.id); REQUIRE(entry);
    auto display=const_cast<pack::AttachmentDisplay*>(packs.attachmentDisplay(*entry->index.display)); REQUIRE(display);
    for (auto const& [value,hex] : std::vector<std::pair<nlohmann::json,std::string>>{
        {{{"default_color","0x00ff00"}},"#00FF00"},{{{"default_color","#0000FF"}},"#0000FF"},
        {nlohmann::json::object(),"#FF0000"},{{{"default_color","bad"}},"#FFFFFF"}}) {
        display->raw["laser"]=value;
        CHECK(pack::buildItemTooltip(packs,peq,"zh_cn").lines[1].find("镭射颜色: "+hex)!=std::string::npos);
    }
    pack::TooltipState state; state.laserColor=0x123456;
    display->raw["laser"]=nlohmann::json::object();
    CHECK(pack::buildItemTooltip(packs,peq,"zh_cn",state).lines[1].find("#123456")!=std::string::npos);
    display->raw.erase("laser");
    CHECK_FALSE(hasLaserLine(pack::buildItemTooltip(packs,peq,"zh_cn")));
    display->raw["laser"]="not an object";
    CHECK_FALSE(hasLaserLine(pack::buildItemTooltip(packs,peq,"zh_cn")));
    // Java shows a stored colour even when the display has no laser config.
    display->raw.erase("laser");
    CHECK(hasLaserLine(pack::buildItemTooltip(packs,peq,"zh_cn",state)));
}
TEST_CASE("Attachments without a laser config or stored colour have no laser colour line") {
    auto packs=laserPacks();
    CHECK_FALSE(hasLaserLine(pack::buildItemTooltip(packs,ta31,"zh_cn")));
    CHECK_FALSE(hasLaserLine(pack::buildItemTooltip(packs,ta31,"en_us")));
    auto entry=const_cast<pack::AttachmentEntry*>(packs.attachment(peq.id)); REQUIRE(entry);
    entry->index.display=pack::ResourceId{"missing","display"};
    CHECK_FALSE(hasLaserLine(pack::buildItemTooltip(packs,peq,"zh_cn")));
}
TEST_CASE("Laser colour line sits after the hider lines and before zoom and modifier lines") {
    auto packs=laserPacks();
    auto entry=const_cast<pack::AttachmentEntry*>(packs.attachment(ta31.id)); REQUIRE(entry);
    auto display=const_cast<pack::AttachmentDisplay*>(packs.attachmentDisplay(*entry->index.display)); REQUIRE(display);
    display->raw["laser"]=nlohmann::json{{"default_color","0xFF6060"}};
    entry->data.flashHider=.5f; entry->data.smokeHider=2.f;
    entry->data.modifier["recoil_push"]=nlohmann::json{{"addend",1}};
    auto tooltip=pack::buildItemTooltip(packs,ta31,"zh_cn");
    auto push=indexOf(tooltip,packs.localize("tooltip.tacz.attachment.recoil_push","zh_cn"));
    auto flash=indexOf(tooltip,packs.localize("tooltip.tacz.attachment.flash_hider.decrease","zh_cn"));
    auto smoke=indexOf(tooltip,packs.localize("tooltip.tacz.attachment.smoke_hider.increase","zh_cn"));
    auto laser=indexOf(tooltip,"镭射颜色");
    auto zoom=indexOf(tooltip,"放大倍率");
    auto ads=indexOf(tooltip,"开镜时间");
    REQUIRE((push && flash && smoke && laser && zoom && ads));
    CHECK(*push<*flash); CHECK(*flash<*smoke); CHECK(*smoke<*laser); CHECK(*laser<*zoom); CHECK(*zoom<*ads);
}
TEST_CASE("Different laser colours never produce the same tooltip text, so cached hover content is not shared") {
    auto packs=laserPacks();
    std::set<std::string> texts;
    texts.insert(pack::buildItemTooltip(packs,peq,"zh_cn").text());
    for (int color:{0xFF6060,0xFF5050,0xFF0000,0x00FF00,0x010203}) {
        pack::TooltipState state; state.laserColor=color;
        texts.insert(pack::buildItemTooltip(packs,peq,"zh_cn",state).text());
    }
    // 0xFF6060 stored equals the default text; the other five colours are all distinct.
    CHECK(texts.size()==5);
    pack::TooltipState a,b; a.laserColor=0xFF5050; b.laserColor=0xFF5051;
    CHECK(pack::buildItemTooltip(packs,peq,"zh_cn",a).text()!=pack::buildItemTooltip(packs,peq,"zh_cn",b).text());
}
