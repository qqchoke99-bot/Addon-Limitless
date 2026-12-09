#include <doctest/doctest.h>
#include <filesystem>
#include <algorithm>
#include "pack/GunPackLoader.h"
#include "pack/GunPackParser.h"
#include "pack/ItemTooltip.h"
#include "pack/GiveAttachmentArguments.h"

using namespace tacz::pack;
namespace {
class AttachmentMemoryPack final : public PackSource {
public:
    std::string label;
    std::map<std::string,std::string> files;
    explicit AttachmentMemoryPack(std::string name):label(std::move(name)) {
        files["gunpack.meta.json"]=R"({"namespace":"demo","name":"Test","version":"1"})";
    }
    std::string const& name() const override { return label; }
    std::vector<std::string> list(std::string_view prefix) const override {
        std::vector<std::string> out;
        for (auto const& [path,text]:files) if (path.starts_with(prefix)) out.push_back(path);
        return out;
    }
    std::optional<std::string> read(std::string_view path) const override {
        auto it=files.find(std::string(path)); return it==files.end() ? std::nullopt : std::optional(it->second);
    }
};
auto memoryPack(std::string name,std::string title="First") {
    auto out=std::make_unique<AttachmentMemoryPack>(std::move(name));
    out->files["data/demo/index/attachments/nested/scope.json"]=R"({"name":"demo.scope","tooltip":"demo.tip","data":"demo:nested/scope","display":"demo:nested/scope","type":"scope","sort":99999})";
    out->files["data/demo/data/attachments/nested/scope.json"]=R"({"weight":2,"extended_mag_level":3,"flash_hider":0,"smoke_hider":0.5,"smoke_speed_scale":2,"smoke_count_scale":3,"smoke_spread_angle":4,"smoke_spread":0.1,"smoke_direction":[0,1,0],"smoke_directions":[[90,0]],"melee":{"damage":9},"recoil":{"addend":1,"percent":0.2,"multiplier":2,"function":"return base * 2"},"custom:unknown":{"x":[1,2]}})";
    out->files["assets/demo/display/attachments/nested/scope.json"]=R"({"slot":"demo:attachment/slot/scope","model":"demo:scope","texture":"demo:scope","zoom":[1,4],"views":[0,1],"views_fov":[70,30],"scope":true,"sight":true,"show_muzzle":true,"show_mount":false,"fov":65,"idle_scope_height_adjust":0.2,"muzzle_flash_offset":8,"scope_lens":{"unknown":true}})";
    out->files["assets/demo/textures/attachment/slot/scope.png"]="fixture bytes";
    out->files["assets/demo/lang/en_us.json"]=nlohmann::json{{"demo.scope",title},{"demo.tip","First line\nSecond line"},{"tooltip.tacz.attachment.scope","Scope"}}.dump();
    out->files["assets/demo/lang/zh_cn.json"]=R"({"demo.scope":"测试瞄具","tooltip.tacz.attachment.scope":"瞄具"})";
    return out;
}
GunPackRegistry load(std::vector<std::unique_ptr<PackSource>> sources,std::vector<std::string>* warnings=nullptr) {
    GunPackRegistry packs;
    packs.load(std::move(sources),[](auto const&){},[&](auto const& s){if(warnings) warnings->push_back(s);});
    return packs;
}
ResourceId scopeId{"demo","nested/scope"};
}

TEST_CASE("Attachment index data display preserve typed values and complete modifier JSON") {
    std::vector<std::unique_ptr<PackSource>> sources; sources.push_back(memoryPack("base"));
    auto packs=load(std::move(sources)); auto entry=packs.attachment(scopeId); REQUIRE(entry);
    CHECK(entry->index.sort==65536); CHECK(entry->index.stackSize==1);
    CHECK(entry->data.weight==2); CHECK(entry->data.extendedMagLevel==3);
    CHECK(entry->data.flashHider==0); CHECK(entry->data.smokeHider==0.5f);
    CHECK(entry->data.smokeSpeedScale==2); CHECK(entry->data.smokeCountScale==3);
    CHECK(entry->data.smokeSpreadAngle==4); CHECK(entry->data.smokeSpread==0.1f);
    REQUIRE(entry->data.melee); CHECK(entry->data.melee->damage==9);
    CHECK(entry->data.modifier==entry->data.raw);
    CHECK(entry->data.modifier["recoil"]["function"]=="return base * 2");
    CHECK(entry->data.modifier["custom:unknown"]["x"]==nlohmann::json::array({1,2}));
    auto d=packs.attachmentDisplay(*entry->index.display); REQUIRE(d);
    CHECK(d->scope); CHECK(d->sight); CHECK(d->showMuzzle); CHECK_FALSE(d->showMount);
    CHECK(d->zoom==std::vector<float>{1,4}); CHECK(d->views==std::vector<int>{0,1});
    CHECK(d->viewsFov==std::vector<float>{70,30}); CHECK(d->fov==65);
    CHECK(d->idleScopeHeightAdjust==0.2f); CHECK(d->muzzleFlashOffset==8);
    CHECK(d->raw["scope_lens"]["unknown"]==true);
    packs.clear(); CHECK(packs.attachments().empty()); CHECK_FALSE(packs.attachmentDisplay(scopeId));
}
TEST_CASE("Attachment nested index data and display use last delegate while texture reads use first") {
    for (bool reverse:{false,true}) {
        auto a=memoryPack("A","A"),b=memoryPack("B","B");
        a->files["assets/demo/display/attachments/nested/scope.json"]=R"({"slot":"demo:a"})";
        b->files["assets/demo/display/attachments/nested/scope.json"]=R"({"slot":"demo:b"})";
        a->files["data/demo/data/attachments/nested/scope.json"]="{weight:1}";
        b->files["data/demo/data/attachments/nested/scope.json"]="{weight:2}";
        a->files["assets/demo/textures/shared.png"]="A"; b->files["assets/demo/textures/shared.png"]="B";
        std::vector<std::unique_ptr<PackSource>> sources;
        if (reverse) { sources.push_back(std::move(b)); sources.push_back(std::move(a)); }
        else { sources.push_back(std::move(a)); sources.push_back(std::move(b)); }
        auto packs=load(std::move(sources)); auto entry=packs.attachment(scopeId); REQUIRE(entry);
        CHECK(entry->packName==(reverse ? "A" : "B")); CHECK(entry->data.weight==(reverse ? 1 : 2));
        CHECK(packs.attachmentDisplay(scopeId)->slot->path==(reverse ? "a" : "b"));
        CHECK(packs.readFile("assets/demo/textures/shared.png")== (reverse ? "B" : "A"));
    }
}
TEST_CASE("Attachment bad files are isolated and a broken overriding file never revives an older entry") {
    struct Row { std::string path,json; bool exists; };
    for (auto const& row:std::vector<Row>{
        {"data/demo/index/attachments/nested/scope.json","{",false},
        {"data/demo/index/attachments/nested/scope.json","{}",false},
        {"data/demo/index/attachments/nested/scope.json",R"({"type":"other","data":"demo:nested/scope"})",false},
        {"data/demo/data/attachments/nested/scope.json",R"({"weight":[]})",false},
        {"data/demo/data/attachments/nested/scope.json","{}",true},
        {"assets/demo/display/attachments/nested/scope.json",R"({"zoom":"bad"})",true},
        {"assets/demo/display/attachments/nested/scope.json","{}",true}}) {
        CAPTURE(row.path);
        CAPTURE(row.json);
        auto base=memoryPack("base"),overridePack=memoryPack("override"); overridePack->files[row.path]=row.json;
        overridePack->files["data/demo/index/attachments/good.json"]=R"({"type":"grip","data":"demo:good"})";
        overridePack->files["data/demo/data/attachments/good.json"]="{}";
        std::vector<std::unique_ptr<PackSource>> sources; sources.push_back(std::move(base)); sources.push_back(std::move(overridePack));
        std::vector<std::string> warnings; auto packs=load(std::move(sources),&warnings);
        CHECK(bool(packs.attachment(scopeId))==row.exists); REQUIRE(packs.attachment({"demo","good"}));
        CHECK(packs.packs().size()==2);
        if (row.json!="{}") CHECK_FALSE(warnings.empty());
    }
}
TEST_CASE("Attachment tag stacks merge in delegate order and preserve nested cyclic hash references without expanding") {
    auto a=memoryPack("A"),b=memoryPack("B");
    std::string prefix="data/demo/tacz_tags/attachments/";
    a->files[prefix+"allow_attachments/nested/gun.json"]=R"(["#demo:a","demo:nested/scope"] )";
    b->files[prefix+"allow_attachments/nested/gun.json"]=R"(["demo:nested/scope","#demo:b"])";
    a->files[prefix+"a.json"]=R"(["#demo:b"])"; b->files[prefix+"b.json"]=R"(["#demo:a"])";
    b->files[prefix+"bad.json"]=R"(["demo:must_not_leak",null])";
    std::vector<std::unique_ptr<PackSource>> sources; sources.push_back(std::move(a)); sources.push_back(std::move(b));
    std::vector<std::string> warnings; auto packs=load(std::move(sources),&warnings);
    CHECK(packs.allowAttachments().at({"demo","nested/gun"})==std::vector<std::string>{"#demo:a","demo:nested/scope","#demo:b"});
    CHECK(packs.attachmentTags().at({"demo","a"})==std::vector<std::string>{"#demo:b"});
    CHECK(packs.attachmentTags().at({"demo","b"})==std::vector<std::string>{"#demo:a"});
    CHECK(packs.attachmentTags().at({"demo","bad"}).empty()); CHECK_FALSE(warnings.empty());
    packs.clear(); CHECK(packs.allowAttachments().empty()); CHECK(packs.attachmentTags().empty());
}
TEST_CASE("Give attachment RawText accepts one namespaced or quoted ID and rejects count or invalid input") {
    struct Row { std::string text,id; GiveAmmoError error; };
    for (auto const& row:std::vector<Row>{
        {"tacz:scope","tacz:scope",GiveAmmoError::None},{"scope","minecraft:scope",GiveAmmoError::None},
        {"\"tacz:scope\"","tacz:scope",GiveAmmoError::None},{" \"scope\" \t","minecraft:scope",GiveAmmoError::None},
        {"　tacz:scope　","tacz:scope",GiveAmmoError::None},
        {"","",GiveAmmoError::MissingId},{" \t","",GiveAmmoError::MissingId},
        {"\"\"","",GiveAmmoError::InvalidId},{"tacz:","",GiveAmmoError::InvalidId},
        {"TACZ:scope","",GiveAmmoError::InvalidId},{"tacz:scope 1","",GiveAmmoError::ExtraArguments},
        {"tacz:scope 2","",GiveAmmoError::ExtraArguments},{"tacz:scope extra","",GiveAmmoError::ExtraArguments},
        {"\"tacz:scope","",GiveAmmoError::InvalidQuotes},{"\"scope\"tail","",GiveAmmoError::InvalidQuotes},
        {"tacz:sc\"ope","",GiveAmmoError::InvalidQuotes}}) {
        CAPTURE(row.text); auto args=parseGiveAttachmentArguments(row.text); CHECK(args.error==row.error);
        if (row.error==GiveAmmoError::None) { REQUIRE(args.id); CHECK(args.id->toString()==row.id); CHECK(args.count==1); }
    }
}
TEST_CASE("Attachment names icons tooltips and missing data fallbacks share the generic item path") {
    auto source=memoryPack("base"); std::vector<std::unique_ptr<PackSource>> sources; sources.push_back(std::move(source));
    auto packs=load(std::move(sources)); ItemIdentity identity{ItemKind::Attachment,scopeId};
    CHECK(itemName(packs,identity,"en_US")=="First"); CHECK(itemName(packs,identity,"zh-CN")=="测试瞄具");
    CHECK(itemName(packs,identity,"fr_FR")=="First");
    CHECK(itemIcon(packs,identity)=="assets/demo/textures/attachment/slot/scope.png");
    auto tooltip=buildItemTooltip(packs,identity,"en_us");
    CHECK(tooltip.lines==std::vector<std::string>{"§r§fFirst§r","§7First line§r","§7Second line§r",
        "§a+ Reduce Muzzle Flash§r","§a+ Reduce Muzzle Smoke§r","§6Zoom: x1.0, x4.0§r",
        "§c+ Weight§r","§7Press [Shift] to see the support guns§r"});
    CHECK(buildItemTooltip(packs,identity,"zh_cn").text().find("§9瞄具")==std::string::npos);
    CHECK(buildItemTooltip(packs,identity,"en_us",{},"Custom").lines.front()=="§r§fCustom§r");
    CHECK(itemUserData(identity)==nlohmann::json{{"AttachmentId","demo:nested/scope"}});
    for (auto kind:{ItemKind::Gun,ItemKind::Ammo,ItemKind::Attachment}) {
        ItemIdentity missing{kind,{"missing","unknown"}};
        CHECK(itemName(packs,missing,"zh_cn")=="missing:unknown"); CHECK_FALSE(itemIcon(packs,missing));
        CHECK(buildItemTooltip(packs,missing,"en_us").lines.front()=="§r§fmissing:unknown§r");
    }
    auto display=const_cast<AttachmentDisplay*>(packs.attachmentDisplay(scopeId)); REQUIRE(display);
    display->slot=ResourceId{"demo","missing"}; CHECK_FALSE(itemIcon(packs,identity));
    display->slot.reset(); CHECK_FALSE(itemIcon(packs,identity));
}
TEST_CASE("Reference default pack attachment smoke uses real index data display and tag layout") {
    std::vector<std::unique_ptr<PackSource>> sources;
    sources.push_back(openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    auto packs=load(std::move(sources)); REQUIRE_FALSE(packs.attachments().empty());
    REQUIRE_FALSE(packs.allowAttachments().empty()); REQUIRE_FALSE(packs.attachmentTags().empty());
    size_t icons=0;
    for (auto const& [id,entry]:packs.attachments()) {
        CHECK(entry.index.data.has_value()); CHECK_FALSE(entry.index.type.empty());
        CHECK(entry.data.raw.is_object());
        if (itemIcon(packs,{ItemKind::Attachment,id})) ++icons;
    }
    CHECK(icons>0);
}
TEST_CASE("Reference 1.2 default pack attachments load independently of rendering") {
    auto root=std::filesystem::path(TACZ_PROJECT_DIR)/"_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
    if (!std::filesystem::is_regular_file(root/"gunpack.meta.json")) return;
    std::vector<std::unique_ptr<PackSource>> sources; sources.push_back(openFolderPack(root));
    std::vector<std::string> warnings; auto packs=load(std::move(sources),&warnings);
    size_t expected=0;
    for (auto const& file:std::filesystem::recursive_directory_iterator(root/"data/tacz/index/attachments"))
        if (file.is_regular_file() && file.path().extension()==".json") ++expected;
    CHECK(packs.attachments().size()==expected);
    auto entry=packs.attachment({"tacz","scope_acog_ta31"}); REQUIRE(entry);
    CHECK(entry->data.modifier.contains("ads_addend"));
    CHECK(itemIcon(packs,{ItemKind::Attachment,entry->id}).has_value());
    CHECK_FALSE(packs.allowAttachments().empty());
}
