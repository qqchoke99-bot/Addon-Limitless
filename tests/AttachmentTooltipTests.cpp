#include <doctest/doctest.h>
#include "pack/ItemTooltip.h"
#include "pack/AttachmentCompatibility.h"
using namespace tacz;
namespace {
auto tooltipPacks() {
    pack::GunPackRegistry packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_PROJECT_DIR)/
        "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun"));
    packs.load(std::move(sources),[](auto const&){},[](auto const&){}); return packs;
}
pack::ItemIdentity scope{pack::ItemKind::Attachment,{"tacz","scope_acog_ta31"}};
}
TEST_CASE("Java TA31 attachment tooltip has zoom ads weight shift and pack footer without type line") {
    auto packs=tooltipPacks();
    auto text=pack::buildItemTooltip(packs,scope,"zh_CN");
    REQUIRE(text.lines.size()==6);
    CHECK(text.lines[0].find("§a")!=std::string::npos);
    CHECK(text.lines[1]=="§6放大倍率：x2.5§r");
    CHECK(text.lines[2]=="§c+ 开镜时间§r"); CHECK(text.lines[3]=="§c+ 重量§r");
    CHECK(text.lines[4]=="§7按下 [Shift] 键查看支持枪械§r");
    CHECK(text.lines[5].starts_with("§9§o"));
    CHECK(pack::buildItemTooltip(packs,scope,"en_us").lines[2]=="§c+ ADS Time§r");
}
TEST_CASE("Attachment tooltip modifier table covers defaults signs colors legacy and scripted modifiers") {
    auto packs=tooltipPacks(); auto entry=const_cast<pack::AttachmentEntry*>(packs.attachment(scope.id)); REQUIRE(entry);
    struct Row { nlohmann::json raw; std::string expected; bool shown=true; };
    for (auto const& row:std::vector<Row>{
        {{{"ads",{{"addend",.1}}}},"§c+ 开镜时间"},
        {{{"ads",{{"addend",-.1}}}},"§a- 开镜时间"},
        {{{"ads",{{"percent",-.5}}}},"§a- 开镜时间"},
        {{{"ads",{{"multiplier",2}}}},"§c+ 开镜时间"},
        {{{"ads",{{"addend",0},{"percent",0},{"multiplier",1}}}},"开镜时间",false},
        {{{"ads",{{"addend",.1},{"function","y = r"}}}},"开镜时间",false},
        {{{"ads",{{"addend",.1},{"function","y = r + 1"}}}},"§c+ 开镜时间"},
        {{{"ads",{{"addend",.1},{"function","return 0"}}}},"§c+ 开镜时间"},
        {{{"ads_addend",.1}},"§c+ 开镜时间"},
        {{{"weight",-1}},"§a- 重量"},
        {{{"weight_modifier",{{"multiplier",2}}}},"§c+ 重量"},
        {{{"damage",{{"percent",.1}}}},"§a+ 伤害"},
        {{{"damage",{{"multiplier",.5}}}},"§c- 伤害"},
        {{{"inaccuracy",{{"addend",1}}}},"§c- 腰际射击精度"},
        {{{"aim_inaccuracy",{{"percent",-.1}}}},"§a+ 瞄准精度"},
        {{{"recoil_modifier",{{"pitch",-.1}}}},"§a- 竖直后座力"},
        {{{"rpm",{{"addend",.1}}}},"射速",false},
        {{{"custom:unknown",{{"addend",99}}}},"伤害",false},
        {nlohmann::json::object(),"开镜时间",false}}) {
        CAPTURE(row.raw); entry->data.modifier=row.raw;
        CHECK((pack::buildItemTooltip(packs,scope,"zh_cn").text().find(row.expected)!=std::string::npos)==row.shown);
    }
}
TEST_CASE("Attachment tooltip zoom is optional display-only and Shift list uses shared allow rules") {
    auto packs=tooltipPacks(); auto entry=const_cast<pack::AttachmentEntry*>(packs.attachment(scope.id)); REQUIRE(entry);
    auto display=const_cast<pack::AttachmentDisplay*>(packs.attachmentDisplay(*entry->index.display)); REQUIRE(display);
    for (auto zoom:{std::optional<std::vector<float>>{},std::optional(std::vector<float>{1,2.5f,4})}) {
        display->zoom=zoom;
        auto text=pack::buildItemTooltip(packs,scope,"zh_cn").text();
        CHECK((text.find("放大倍率")!=std::string::npos)==zoom.has_value());
        if (zoom) CHECK(text.find("x1.0, x2.5, x4.0")!=std::string::npos);
    }
    entry->index.display=pack::ResourceId{"missing","display"};
    auto text=pack::buildItemTooltip(packs,scope,"zh_cn").text(); CHECK(text.find("放大倍率")==std::string::npos);
    CHECK(text.find("+ 开镜时间")!=std::string::npos); CHECK(text.find("§9§o")!=std::string::npos);
    pack::TooltipState state; state.attachmentShift=true;
    auto shifted=pack::buildItemTooltip(packs,scope,"zh_cn",state);
    CHECK(shifted.text().find("按下 [Shift]")==std::string::npos);
    CHECK(shifted.text().find("支持枪械：")!=std::string::npos);
    auto tags=pack::attachmentRuleTags(packs); size_t expected=0;
    for (auto const& [id,gun]:packs.guns()) if (gun::allowAttachment(id.toString(),scope.id.toString(),"SCOPE",tags,&gun.data.allowAttachmentTypes)) {
        if (expected++<pack::AttachmentGunNameLimit) CHECK(shifted.text().find(pack::itemName(packs,{pack::ItemKind::Gun,id},"zh_cn"))!=std::string::npos);
    }
    CHECK(expected>0); CHECK(shifted.lines.size()==std::min(expected,pack::AttachmentGunNameLimit)+5+(expected>pack::AttachmentGunNameLimit));
}
TEST_CASE("Cached attachment tooltip switches both ways without rebuilding original hover text") {
    auto packs=tooltipPacks();
    for (auto locale:{"en_us","zh_cn"}) {
        pack::AttachmentTooltipVariants cached{
            pack::buildItemTooltip(packs,scope,locale).text(),
            pack::buildItemTooltip(packs,scope,locale,pack::TooltipState{.attachmentShift=true}).text()};
        for (bool held:{false,true,true,false,true,false}) {
            auto text=cached.select(held);
            CHECK((text.find(packs.localize("tooltip.tacz.attachment.yaw.shift",locale))!=std::string::npos)==!held);
            CHECK((text.find(packs.localize("tooltip.tacz.attachment.yaw.support",locale))!=std::string::npos)==held);
            CHECK(pack::tooltipLines(text).front()==pack::buildItemTooltip(packs,scope,locale).lines.front());
            CHECK(pack::tooltipLines(text).back().starts_with("§9§o"));
        }
    }
}
TEST_CASE("Attachment supported gun names have a bounded text adaptation at 0 16 17 and many guns") {
    auto packs=tooltipPacks();
    auto& guns=const_cast<std::map<pack::ResourceId,pack::GunEntry>&>(packs.guns());
    REQUIRE_FALSE(guns.empty()); auto sample=guns.begin()->second;
    auto& attachments=const_cast<std::map<pack::ResourceId,pack::AttachmentEntry>&>(packs.attachments());
    auto attachment=attachments.at(scope.id);
    // Explicit root rule avoids fixture tag dependencies for the boundary table.
    attachment.id={"test","scope"}; attachments.emplace(attachment.id,attachment);
    auto& tags=const_cast<pack::AttachmentTagTable&>(packs.allowAttachments());
    auto& ruleTags=const_cast<gun::AttachmentTagTable&>(packs.ruleTags());
    for (size_t count:{0u,1u,16u,17u,256u}) {
        guns.clear(); tags.clear(); ruleTags.clear();
        for (size_t i=0;i<count;++i) {
            pack::ResourceId id{"test","gun_"+std::to_string(1000+i)};
            auto gun=sample; gun.id=id; gun.data.allowAttachmentTypes={"SCOPE"}; guns.emplace(id,gun);
            tags[id]={"test:scope"};
            ruleTags[id.ns+":allow_attachments/"+id.path]={"test:scope"};
        }
        auto identity=pack::ItemIdentity{pack::ItemKind::Attachment,attachment.id};
        auto plain=pack::buildItemTooltip(packs,identity,"en_us");
        auto expanded=pack::buildItemTooltip(packs,identity,"en_us",pack::TooltipState{.attachmentShift=true});
        CAPTURE(count);
        CHECK(expanded.lines.size()==plain.lines.size()+std::min(count,pack::AttachmentGunNameLimit)+(count>pack::AttachmentGunNameLimit));
        CHECK((expanded.text().find("more guns")!=std::string::npos)==(count>pack::AttachmentGunNameLimit));
        if (count>pack::AttachmentGunNameLimit) CHECK(expanded.text().find(std::to_string(count-pack::AttachmentGunNameLimit)+" more guns")!=std::string::npos);
    }
}
TEST_CASE("Tooltip line splitting preserves formatting lore and empty lines") {
    CHECK(pack::tooltipLines("").empty());
    CHECK(pack::tooltipLines("§aTitle§r\n\n§7Lore§r")==std::vector<std::string>{"§aTitle§r","","§7Lore§r"});
    CHECK(pack::tooltipLines("one\n")==std::vector<std::string>{"one"});
}
TEST_CASE("Attachment tooltip content keys distinguish equal visible titles without visible glyphs") {
    auto first=pack::tooltipIdentityMarker("test:first"),second=pack::tooltipIdentityMarker("test:second");
    CHECK(first!=second);
    CHECK(pack::stripFormatting("§aSame title§r"+first)=="Same title");
    CHECK(pack::stripFormatting("§aSame title§r"+second)=="Same title");
    CHECK(first==pack::tooltipIdentityMarker("test:first"));
}
TEST_CASE("Attachment muzzle summaries ignore negative nonfinite and identity factors like Java") {
    auto packs=tooltipPacks(); auto entry=const_cast<pack::AttachmentEntry*>(packs.attachment(scope.id)); REQUIRE(entry);
    struct Row { std::optional<float> value; std::string color,suffix; };
    for (auto const& row:std::vector<Row>{
        {std::nullopt,"",""},{-1,"",""},{std::numeric_limits<float>::infinity(),"",""},
        {std::numeric_limits<float>::quiet_NaN(),"",""},{1,"",""},
        {0,"§a","decrease"},{.5f,"§a","decrease"},{2,"§c","increase"}}) {
        entry->data.flashHider=row.value; entry->data.smokeHider=row.value;
        auto tooltip=pack::buildItemTooltip(packs,scope,"en_us");
        for (auto key:{"flash_hider","smoke_hider"}) {
            auto prefix=std::string("tooltip.tacz.attachment.")+key;
            auto decrease=packs.localize(prefix+".decrease","en_us");
            auto increase=packs.localize(prefix+".increase","en_us");
            if (row.suffix.empty()) {
                CHECK(tooltip.text().find(decrease)==std::string::npos);
                CHECK(tooltip.text().find(increase)==std::string::npos);
            } else CHECK(tooltip.text().find(row.color+packs.localize(prefix+"."+row.suffix,"en_us"))!=std::string::npos);
        }
    }
}
TEST_CASE("decodeTooltipIdentityMarker round-trips embedded markers and rejects malformed inputs") {
    for (std::string_view id:{"tacz:scope_acog_ta31","custom_pack:nested/muzzle_01","a:b.c-d_e"}) {
        auto marker=pack::tooltipIdentityMarker(id);
        CHECK(pack::decodeTooltipIdentityMarker(marker)==pack::ResourceId::parse(id));
        CHECK(pack::decodeTooltipIdentityMarker("§r§fSame §eTitle§r"+marker+"\n§7+ Weight§r")==pack::ResourceId::parse(id));
    }
    CHECK_FALSE(pack::decodeTooltipIdentityMarker("").has_value());
    CHECK_FALSE(pack::decodeTooltipIdentityMarker("§r§r").has_value());
    CHECK_FALSE(pack::decodeTooltipIdentityMarker("§r§7§4").has_value()); // missing closing §r
    CHECK_FALSE(pack::decodeTooltipIdentityMarker("§r§7§4§6§r").has_value()); // odd nibble count
    CHECK_FALSE(pack::decodeTooltipIdentityMarker("§r§7§g§r").has_value()); // non-hex nibble
    CHECK_FALSE(pack::decodeTooltipIdentityMarker("§r§4§1§3§a§6§2§r").has_value()); // uppercase 'A' invalid in ResourceId
    CHECK_FALSE(pack::decodeTooltipIdentityMarker("§r§2§0§r").has_value()); // space invalid in ResourceId
    CHECK_FALSE(pack::decodeTooltipIdentityMarker("Line 0\n"+pack::tooltipIdentityMarker("tacz:scope_acog_ta31")).has_value()); // line 1 ignored
}
TEST_CASE("buildAttachmentTooltip with includeSupportedGuns=false pairs equivalently with buildSupportedGunIcons") {
    auto packs=tooltipPacks();
    auto full=pack::buildAttachmentTooltip(packs,scope.id,"en_us");
    auto textOnly=pack::buildAttachmentTooltip(packs,scope.id,"en_us",{},{},{},false);
    CHECK(textOnly.upperLines==full.upperLines);
    CHECK(textOnly.shiftHint==full.shiftHint);
    CHECK(textOnly.supportBanner==full.supportBanner);
    CHECK(textOnly.lowerLines==full.lowerLines);
    CHECK(textOnly.supportedGuns.empty());

    auto icons=pack::buildSupportedGunIcons(packs,scope.id);
    CHECK_FALSE(icons.empty());
    CHECK(icons==full.supportedGuns);
    CHECK(pack::buildSupportedGunIcons(packs,{"missing","attachment"}).empty());
}
TEST_CASE("buildSupportedGunIcons resolves gun allow_attachments and #tag rules from packs.ruleTags") {
    auto packs=tooltipPacks();
    auto& guns=const_cast<std::map<pack::ResourceId,pack::GunEntry>&>(packs.guns());
    REQUIRE_FALSE(guns.empty());
    auto sample=guns.begin()->second;
    auto& attachments=const_cast<std::map<pack::ResourceId,pack::AttachmentEntry>&>(packs.attachments());
    auto att=attachments.at(scope.id);
    att.id={"test","tagged_scope"};
    attachments.emplace(att.id,att);

    guns.clear();
    auto gunByTag=sample; gunByTag.id={"test","tag_rifle"}; gunByTag.data.allowAttachmentTypes={"SCOPE"}; guns.emplace(gunByTag.id,gunByTag);
    auto gunBlocked=sample; gunBlocked.id={"test","blocked_rifle"}; gunBlocked.data.allowAttachmentTypes={"SCOPE"}; guns.emplace(gunBlocked.id,gunBlocked);
    auto gunWrongType=sample; gunWrongType.id={"test","wrong_type"}; gunWrongType.data.allowAttachmentTypes={"MUZZLE"}; guns.emplace(gunWrongType.id,gunWrongType);

    auto& ruleTags=const_cast<gun::AttachmentTagTable&>(packs.ruleTags());
    ruleTags.clear();
    ruleTags["test:optics"]={"test:tagged_scope"};
    ruleTags["test:allow_attachments/tag_rifle"]={"#test:optics"};
    ruleTags["test:allow_attachments/wrong_type"]={"#test:optics"};

    auto icons=pack::buildSupportedGunIcons(packs,att.id);
    REQUIRE(icons.size()==1);
    CHECK(icons[0].id==gunByTag.id);
    CHECK(icons==pack::buildAttachmentTooltip(packs,att.id,"en_us").supportedGuns);
}
