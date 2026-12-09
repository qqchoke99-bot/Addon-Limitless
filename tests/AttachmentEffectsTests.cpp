#include <doctest/doctest.h>
#include "gun/AttachmentEffects.h"
#include "gun/AttachmentCommand.h"
#include "gun/GunRuntime.h"
#include "pack/AttachmentEffects.h"
#include "model/Aiming.h"
#include "model/CameraRecoil.h"
#include "gun/ShooterInaccuracy.h"
#include <filesystem>

using namespace tacz;
namespace {
class EffectsPack final : public pack::PackSource {
public:
    std::string label="effects";
    std::map<std::string,std::string> files{
        {"gunpack.meta.json",R"({"namespace":"test","name":"Effects","version":"1"})"},
        {"data/test/index/attachments/mag.json",R"({"type":"extended_mag","data":"test:mag"})"},
        {"data/test/data/attachments/mag.json",R"({"extended_mag_level":1})"}};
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
}
TEST_CASE("magazine data resolves only valid installed slots with exclusive precedence") {
    pack::GunPackRegistry packs; std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(std::make_unique<EffectsPack>()); packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    pack::GunData data; gun::InstalledAttachments installed{};
    CHECK(pack::attachmentMagLevel(packs,data,installed)==0);
    installed[5]="test:mag"; CHECK(pack::attachmentMagLevel(packs,data,installed)==1);
    data.exclusiveAttachments={{"test:mag",{{"extended_mag_level",9}}}};
    CHECK(pack::attachmentMagLevel(packs,data,installed)==3);
    data.exclusiveAttachments={{"test:mag",nlohmann::json::object()}};
    CHECK(pack::attachmentMagLevel(packs,data,installed)==0);
    installed[0]="test:mag"; installed[5].clear(); CHECK_FALSE(pack::attachmentEffectData(packs,data,installed,0));
    installed[5]="test:unknown"; CHECK(pack::attachmentMagLevel(packs,data,installed)==0);
    installed={}; CHECK(pack::attachmentMagLevel(packs,data,installed)==0);
}
TEST_CASE("attachment capacity replaces base by clamped Java magazine level") {
    pack::GunData data; data.ammoAmount=30; data.extendedMagAmmoAmount=std::vector<int>{40,50,60};
    for (auto [level,expected]:std::vector<std::pair<int,int>>{{-1,30},{0,30},{1,40},{2,50},{3,60},{4,60}})
        CHECK(gun::attachmentCapacity(data,level)==expected);
    data.extendedMagAmmoAmount.reset(); CHECK(gun::attachmentCapacity(data,3)==30);
    data.extendedMagAmmoAmount=std::vector<int>{}; CHECK(gun::attachmentCapacity(data,3)==30);
    data.extendedMagAmmoAmount=std::vector<int>{0,-1,60}; CHECK(gun::attachmentCapacity(data,1)==0);
}
TEST_CASE("scope default zoom and model FOV use first view and Java fallback") {
    auto none=gun::scopeView(nullptr,1.4f,45); CHECK(none.zoom==1.4f); CHECK(none.modelFov==45);
    pack::AttachmentDisplay display; display.zoom=std::vector<float>{4,8}; display.viewsFov=std::vector<float>{30,20};
    auto scope=gun::scopeView(&display,1.4f,45); CHECK(scope.zoom==4); CHECK(scope.modelFov==30);
    display.viewsFov.reset(); display.fov=65; CHECK(gun::scopeView(&display,1.4f,45).modelFov==65);
    display.zoom.reset(); CHECK(gun::scopeView(&display,1.4f,45).zoom==1);
    for (float bad:{-1.f,0.f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}) {
        display.zoom=std::vector<float>{bad}; display.fov=bad;
        auto safe=gun::scopeView(&display,1.4f,45); CHECK(safe.zoom==1); CHECK(safe.modelFov==45);
    }
    // Removing the scope returns the exact old values, with no normalization.
    for (float zoom:{1.f,1.25f,2.f}) for (float fov:{45.f,70.f,100.f}) {
        auto old=gun::scopeView(nullptr,zoom,fov); CHECK(old.zoom==zoom); CHECK(old.modelFov==fov);
    }
}
TEST_CASE("magazine exchange follows Java survival and requested creative semantics") {
    struct Row { bool creative; pack::FeedType feed; std::optional<int> dummy; int magazine,returned; std::optional<int> reserve; };
    for (auto row:std::vector<Row>{{true,pack::FeedType::Magazine,{},40,0,{}},
        {false,pack::FeedType::Magazine,{},0,35,{}},{false,pack::FeedType::Magazine,5,0,0,40},
        {false,pack::FeedType::Fuel,5,0,0,5},{false,pack::FeedType::Inventory,{},35,0,{}}}) {
        auto result=gun::exchangeMagazine(35,40,row.creative,row.feed,row.dummy);
        CHECK(result.magazine==row.magazine); CHECK(result.returned==row.returned); CHECK(result.dummy==row.reserve);
    }
    CHECK(gun::exchangeMagazine(0,40,true,pack::FeedType::Magazine,{}).magazine==40);
    CHECK(gun::exchangeMagazine(35,30,false,pack::FeedType::Magazine,5,20).dummy==20);
    CHECK(gun::exchangeMagazine(0,30,false,pack::FeedType::Magazine,25,20).dummy==25);
}
TEST_CASE("attachment multi slot transaction restores all touched ammo and attachment slots") {
    std::vector<gun::AttachmentSlotChange<int>> changes{{0,1,10},{1,2,20},{2,3,30},{3,4,40}};
    for (int fail=-1;fail<4;++fail) {
        std::array<int,4> slots{1,2,3,4}; bool failed=false;
        auto result=gun::commitAttachmentChanges(changes,[&](int slot,int value) {
            slots[slot]=value;
            if (slot==fail && !failed) { failed=true; throw false; }
        },[&](int slot,int value) { return slots[slot]==value; });
        CHECK(result==(fail<0 ? gun::AttachmentCommit::Committed : gun::AttachmentCommit::RolledBack));
        CHECK(slots==(fail<0 ? std::array<int,4>{10,20,30,40} : std::array<int,4>{1,2,3,4}));
    }
    auto rollback=gun::commitAttachmentChanges(changes,[](int,int) { throw false; },[](int,int) { return false; });
    CHECK(rollback==gun::AttachmentCommit::RollbackFailed);
}
TEST_CASE("attachment static modifiers aggregate addends percentages and clamped multipliers") {
    struct Row { double base; std::vector<gun::StaticModifier> modifiers; double expected; };
    for (auto const& row:std::vector<Row>{{10,{},10},{10,{{2,.2,2},{3,.3,.5}},22.5},
        {10,{{0,-2,1}},0},{10,{{0,0,-1}},0},{10,{{0,-2,1},{0,1.5,1}},5},
        {-10,{{2,.2,2},{3,.3,.5}},-7.5}})
        CHECK(gun::evaluateModifiers(row.base,row.modifiers)==doctest::Approx(row.expected));
    auto raw=nlohmann::json{{"ads",{{"addend",.1},{"percent",-.2},{"multiplier",2}}},{"ads_addend",99}};
    CHECK(gun::evaluateModifiers(.2,{gun::propertyModifier(raw,"ads","ads_addend")})==doctest::Approx(.48));
    raw.erase("ads"); CHECK(gun::evaluateModifiers(.2,{gun::propertyModifier(raw,"ads","ads_addend")})==doctest::Approx(99.2));
    raw["ads"]={{"function","return value * 2"}}; CHECK(gun::propertyModifier(raw,"ads").scripted);
    CHECK_FALSE(gun::staticModifier(nullptr).scripted);
}
TEST_CASE("muzzle silence suppresses flash unless explicit flash hider overrides") {
    CHECK(gun::muzzleFlashScale(nullptr)==1);
    for (auto const& [raw,expected]:std::vector<std::pair<nlohmann::json,float>>{
        {nlohmann::json::object(),1},{{{"silence",{{"use_silence_sound",true}}}},0},
        {{{"silence",{{"use_silence_sound",false}}}},1},{{{"show_muzzle",false}},1},
        {{{"flash_hider",.5},{"silence",{{"use_silence_sound",true}}}},.5},{{{"flash_hider",0}},0}})
        CHECK(gun::muzzleFlashScale(&raw)==expected);
}
TEST_CASE("silence sound switches key and volume across attachments and exclusive overrides") {
    CHECK(std::string_view(gun::shootSoundKey(false))=="shoot");
    CHECK(std::string_view(gun::shootSoundKey(true))=="silence");
    CHECK(std::string_view(gun::shootSoundKey(false,true))=="shoot_3p");
    CHECK(std::string_view(gun::shootSoundKey(true,true))=="silence_3p");
    CHECK(gun::shootSoundVolume(false)==doctest::Approx(0.64f));
    CHECK(gun::shootSoundVolume(true)==doctest::Approx(0.36f));
    CHECK_FALSE(gun::useSilenceSound(nullptr));
    auto pack=std::make_unique<EffectsPack>();
    pack->files["data/test/index/attachments/silencer.json"]=R"({"type":"muzzle","data":"test:silencer"})";
    pack->files["data/test/data/attachments/silencer.json"]=R"({"silence":{"use_silence_sound":true}})";
    pack->files["data/test/index/attachments/loud.json"]=R"({"type":"muzzle","data":"test:loud"})";
    pack->files["data/test/data/attachments/loud.json"]=R"({"silence":{"use_silence_sound":false}})";
    pack::GunPackRegistry packs; std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(std::move(pack)); packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    pack::GunData data; gun::InstalledAttachments installed{};
    CHECK_FALSE(pack::attachmentUseSilenceSound(packs,data,installed));
    installed[1]="test:loud"; CHECK_FALSE(pack::attachmentUseSilenceSound(packs,data,installed));
    installed[1]="test:silencer"; CHECK(pack::attachmentUseSilenceSound(packs,data,installed));
    data.exclusiveAttachments={{"test:silencer",{{"silence",{{"use_silence_sound",false}}}}}};
    CHECK_FALSE(pack::attachmentUseSilenceSound(packs,data,installed));
    installed[1]="test:loud";
    data.exclusiveAttachments={{"test:loud",{{"silence",{{"use_silence_sound",true}}}}}};
    CHECK(pack::attachmentUseSilenceSound(packs,data,installed));
    installed[0]="test:silencer"; installed[1].clear(); // wrong slot ignored
    CHECK_FALSE(pack::attachmentUseSilenceSound(packs,data,installed));
}
TEST_CASE("attachment property integration preserves no-attachment FOV and recoil pointwise") {
    pack::GunPackRegistry packs; pack::GunData data; gun::InstalledAttachments installed{};
    for (auto key:{"ads","ammo_speed","weight_modifier","inaccuracy"}) for (double base:{0.,.2,10.,-2.})
        CHECK(pack::attachmentProperty(packs,data,installed,base,key)==base);
    for (int tick=0;tick<=100;++tick) {
        float progress=tick/100.f;
        auto scope=gun::scopeView(nullptr,1.4f,45);
        CHECK(model::worldAimFov(70,scope.zoom,progress,{})==model::worldAimFov(70,1.4f,progress,{}));
        CHECK(model::modelAimFov(70,scope.modelFov,progress,{})==model::modelAimFov(70,45,progress,{}));
    }
    std::vector<pack::RecoilKeyFrame> frames{{0,{-1,2}},{.1f,{-2,3}}}; std::mt19937 a{12},b{12},c{12};
    auto before=model::buildRecoilCurve(frames,.75f,a);
    auto after=model::buildRecoilCurve(frames,static_cast<float>(gun::evaluateModifiers(.75f,{})),b);
    auto modified=model::buildRecoilCurve(frames,static_cast<float>(gun::evaluateModifiers(.75f,{{0,-.5,1}})),c);
    REQUIRE(before.spline); REQUIRE(after.spline); REQUIRE(modified.spline);
    for (int ms=0;ms<=130;++ms) {
        CHECK(before.spline->evaluate(ms)==after.spline->evaluate(ms));
        CHECK(modified.spline->evaluate(ms).value()==doctest::Approx(before.spline->evaluate(ms).value()*.5));
    }
}
TEST_CASE("attachment data applies old recoil percent and distinct inaccuracy states") {
    auto source=std::make_unique<EffectsPack>();
    source->files["data/test/data/attachments/mag.json"]=R"({"ads_addend":0.1,"ammo_speed":{"percent":0.5},"weight":2,"recoil_modifier":{"pitch":-0.2,"yaw":-0.4},"inaccuracy_addend":-1,"aim_inaccuracy":{"multiplier":0.5},"sneak_inaccuracy":{"addend":-2}})";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::move(source));
    pack::GunPackRegistry packs; packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    gun::InstalledAttachments installed{}; installed[5]="test:mag"; pack::GunData data;
    CHECK(pack::attachmentProperty(packs,data,installed,.2,"ads","ads_addend")==doctest::Approx(.3));
    CHECK(pack::attachmentProperty(packs,data,installed,10,"ammo_speed")==15);
    CHECK(pack::attachmentProperty(packs,data,installed,5,"weight_modifier","weight")==7);
    CHECK(gun::evaluateModifiers(10,pack::attachmentRecoil(packs,data,installed,"pitch"))==8);
    CHECK(gun::evaluateModifiers(10,pack::attachmentRecoil(packs,data,installed,"yaw"))==6);
    for (auto [type,value]:std::vector<std::pair<pack::InaccuracyType,float>>{{pack::InaccuracyType::Stand,4},
        {pack::InaccuracyType::Move,4},{pack::InaccuracyType::Aim,2.5f},{pack::InaccuracyType::Sneak,3},{pack::InaccuracyType::Lie,5}})
        CHECK(pack::attachmentInaccuracy(packs,data,installed,type,5)==value);
    installed={}; CHECK(pack::attachmentProperty(packs,data,installed,.2,"ads","ads_addend")==.2);
}
TEST_CASE("attachment inaccuracy callback runs before heat and retains input pose") {
    pack::GunData data; data.inaccuracy=std::map<pack::InaccuracyType,float>{{pack::InaccuracyType::Stand,5}};
    gun::AuthInputRing input;
    auto original=gun::authInputInaccuracy(input,data,{},false,false);
    auto same=gun::authInputInaccuracy(input,data,{},false,false,0,false,[](auto,float base) { return base; });
    CHECK(original.value==same.value); CHECK(original.type==same.type); CHECK(original.samples==same.samples);
    auto changed=gun::authInputInaccuracy(input,data,{},false,false,0,false,[](auto,float base) { return base-2; });
    CHECK(changed.value==3);
    data.heat=pack::GunHeatData{}; data.heat->max=10; data.heat->minInaccuracy=1; data.heat->maxInaccuracy=3;
    CHECK(gun::authInputInaccuracy(input,data,{},false,false,5,false,[](auto,float base) { return base-2; }).value==6);
}
TEST_CASE("Java 120 real AK47 magazine scope and Mirage effects resolve from pack") {
    auto folder=std::filesystem::path(TACZ_PROJECT_DIR)/"_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun";
    REQUIRE(std::filesystem::exists(folder));
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(pack::openFolderPack(folder));
    pack::GunPackRegistry packs; packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    auto gun=packs.gun({"tacz","ak47"}); REQUIRE(gun);
    gun::InstalledAttachments installed{};
    CHECK(gun::attachmentCapacity(gun->data,pack::attachmentMagLevel(packs,gun->data,installed))==30);
    installed[5]="tacz:extended_mag_1";
    CHECK(gun::attachmentCapacity(gun->data,pack::attachmentMagLevel(packs,gun->data,installed))==34);
    installed[0]="tacz:scope_acog_ta31";
    auto view=gun::scopeView(pack::installedScope(packs,installed),1,70);
    CHECK(view.zoom==2.5f); CHECK(view.modelFov==30);
    installed[1]="tacz:muzzle_silencer_mirage";
    CHECK(pack::attachmentFlashScale(packs,gun->data,installed)==doctest::Approx(.13f));
    installed[1].clear(); CHECK(pack::attachmentFlashScale(packs,gun->data,installed)==1);
    installed={}; CHECK(pack::attachmentProperty(packs,gun->data,installed,gun->data.aimTime,"ads","ads_addend")==gun->data.aimTime);
}
TEST_CASE("installed modifiers aggregate across slots and run each modifier's function") {
    auto source=std::make_unique<EffectsPack>();
    source->files["data/test/data/attachments/mag.json"]=R"({"ads":{"addend":0.1,"percent":0.2,"multiplier":2}})";
    source->files["data/test/index/attachments/grip.json"]=R"({"type":"grip","data":"test:grip"})";
    source->files["data/test/data/attachments/grip.json"]=R"({"ads":{"addend":0.2,"percent":0.3,"multiplier":0.5}})";
    std::vector<std::unique_ptr<pack::PackSource>> sources; sources.push_back(std::move(source));
    pack::GunPackRegistry packs; packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    pack::GunData data; gun::InstalledAttachments installed{}; installed[3]="test:grip"; installed[5]="test:mag";
    CHECK(pack::attachmentProperty(packs,data,installed,.2,"ads")==doctest::Approx(.75));
    data.exclusiveAttachments={{"test:grip",{{"ads",{{"addend",99},{"function","y = x * 2"}}}}}};
    // (0.2 + 0.1 + 99) * 1.2 * 2 = 238.32, then the grip's function doubles it.
    CHECK(pack::attachmentProperty(packs,data,installed,.2,"ads")==doctest::Approx(476.64));
    // Only the grip's modifier remains: (0.2 + 99) * 1 * 1 = 99.2, then its function doubles it.
    installed[5].clear(); CHECK(pack::attachmentProperty(packs,data,installed,.2,"ads")==doctest::Approx(198.4));
    installed={}; CHECK(pack::attachmentProperty(packs,data,installed,.2,"ads")==.2);
}

TEST_CASE("sound distances match Java defaults, multipliers, and silence distance modifiers") {
    pack::GunData data;
    CHECK(pack::firstPersonFireSoundDistance(data, false) == 64);
    CHECK(pack::firstPersonFireSoundDistance(data, true) == 16);
    data.fireSound.fireMultiplier = 1.5f;
    data.fireSound.silenceMultiplier = 0.5f;
    CHECK(pack::firstPersonFireSoundDistance(data, false) == 96);
    CHECK(pack::firstPersonFireSoundDistance(data, true) == 8);

    auto pack = std::make_unique<EffectsPack>();
    pack->files["data/test/index/attachments/mod_sil.json"] = R"({"type":"muzzle","data":"test:mod_sil"})";
    pack->files["data/test/data/attachments/mod_sil.json"] = R"({"silence":{"distance":{"addend":-32,"multiplier":0.5},"use_silence_sound":true}})";
    pack->files["data/test/index/attachments/legacy_sil.json"] = R"({"type":"muzzle","data":"test:legacy_sil"})";
    pack->files["data/test/data/attachments/legacy_sil.json"] = R"({"silence":{"distance_addend":-48,"use_silence_sound":true}})";
    pack::GunPackRegistry packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(std::move(pack));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    gun::InstalledAttachments installed{};
    CHECK(pack::attachmentBroadcastSoundDistance(packs, data, installed) == 64);
    installed[1] = "test:mod_sil";
    CHECK(pack::attachmentBroadcastSoundDistance(packs, data, installed) == 16);
    installed[1] = "test:legacy_sil";
    CHECK(pack::attachmentBroadcastSoundDistance(packs, data, installed) == 16);
}

TEST_CASE("P1 attachment modifiers resolve bullet amount slug, ignite, explosion fallback, and recoil push") {
    auto pack = std::make_unique<EffectsPack>();
    pack->files["data/tacz/tacz_tags/attachments/intrinsic/slug.json"] = R"(["test:slug_mag"])";
    pack->files["data/test/index/attachments/slug_mag.json"] = R"({"type":"extended_mag","data":"test:mag"})";
    pack->files["data/test/index/attachments/inc.json"] = R"({"type":"muzzle","data":"test:inc"})";
    pack->files["data/test/data/attachments/inc.json"] = R"({"ignite":true,"explosion":{"explode":true,"radius":{"addend":1.5},"damage":{"multiplier":2.0},"knockback":true}})";
    pack->files["data/test/index/attachments/push.json"] = R"({"type":"stock","data":"test:push"})";
    pack->files["data/test/data/attachments/push.json"] = R"({"recoil_push":{"ground_strength":0.8,"air_strength":1.2,"sneak_strength":0.5,"crawl_strength":0.3,"per_projectile":true}})";

    pack::GunPackRegistry packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(std::move(pack));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    pack::GunData data;
    data.bullet.bulletAmount = 8;
    data.bullet.damage       = 24.0f;
    data.fireModes           = {pack::FireMode::Semi};
    data.recoilPush          = pack::GunRecoilPushData{0.2, 0.4, 0.1, 0.05, false};

    gun::InstalledAttachments installed{};
    CHECK(pack::attachmentBulletAmount(packs, data, installed) == 8);
    auto baseShot = pack::attachmentShot(packs, data, installed, pack::FireMode::Semi, {});
    CHECK(baseShot.damage.pelletModifier == doctest::Approx(1.0f / 8.0f));

    installed[5] = "test:slug_mag";
    CHECK(pack::attachmentBulletAmount(packs, data, installed) == 1);
    auto slugShot = pack::attachmentShot(packs, data, installed, pack::FireMode::Semi, {});
    CHECK(slugShot.damage.pelletModifier == doctest::Approx(1.0f));

    auto const baseIgnite = pack::attachmentIgnite(packs, data, {});
    CHECK_FALSE(baseIgnite.entity);
    CHECK_FALSE(baseIgnite.block);
    CHECK_FALSE(pack::attachmentExplosion(packs, data, {}).has_value());

    installed[1] = "test:inc";
    auto const attIgnite = pack::attachmentIgnite(packs, data, installed);
    CHECK(attIgnite.entity);
    CHECK(attIgnite.block);

    auto const attExp = pack::attachmentExplosion(packs, data, installed);
    REQUIRE(attExp.has_value());
    CHECK(attExp->explode);
    CHECK(attExp->radius == doctest::Approx(2.0f));   // default base 0.5 + 1.5
    CHECK(attExp->damage == doctest::Approx(4.0f));   // default base 2.0 * 2.0
    CHECK(attExp->knockback);
    CHECK_FALSE(attExp->destroyBlock);

    auto const basePush = pack::attachmentRecoilPush(packs, data, {});
    REQUIRE(basePush.has_value());
    CHECK(basePush->groundStrength == doctest::Approx(0.2));

    installed[2] = "test:push";
    auto const attPush = pack::attachmentRecoilPush(packs, data, installed);
    REQUIRE(attPush.has_value());
    CHECK(attPush->groundStrength == doctest::Approx(0.8));
    CHECK(attPush->airStrength == doctest::Approx(1.2));
    CHECK(attPush->sneakStrength == doctest::Approx(0.5));
    CHECK(attPush->crawlStrength == doctest::Approx(0.3));
    CHECK(attPush->perProjectile);
}

TEST_CASE("gun runtime uses original attachment calculations for a supplied snapshot") {
    auto source = std::make_unique<EffectsPack>();
    source->files["data/test/data/attachments/mag.json"] =
        R"({"extended_mag_level":1,"rpm":{"multiplier":2},"ammo_speed":{"multiplier":2},"damage":{"multiplier":2},"pierce":{"addend":1}})";
    source->files["data/test/index/attachments/silencer.json"] = R"({"type":"muzzle","data":"test:silencer"})";
    source->files["data/test/data/attachments/silencer.json"] = R"({"silence":{"use_silence_sound":true}})";
    pack::GunPackRegistry packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(std::move(source));
    packs.load(std::move(sources), [](auto const&) {}, [](auto const&) {});

    pack::GunData data;
    data.fireModes = {pack::FireMode::Semi};
    data.ammoAmount = 10;
    data.extendedMagAmmoAmount = std::vector<int>{20};
    data.rpm = 300;
    data.bullet.speed = 10;
    data.bullet.damage = 5;
    data.reload.feed.tactical = 0;
    data.reload.cooldown.tactical = 0;
    gun::GunRuntime runtime(data, gun::identityFor(pack::ResourceId{"test", "gun"}));
    gun::InstalledAttachments installed{};
    installed[5] = "test:mag";
    installed[1] = "test:silencer";
    runtime.setAttachments(installed);
    runtime.setAttachmentRegistry(&packs);
    CHECK(runtime.usesSilencedSound());
    gun::PlayerGunContext context;
    auto shot = runtime.tryShoot({0, 0, 0}, {0, 0, 1}, context);
    REQUIRE(shot.fired);
    REQUIRE(shot.projectiles.size() == 1);
    CHECK(shot.cooldownMs == 100);
    CHECK(shot.projectiles[0].velocity.z == doctest::Approx(2.0));
    CHECK(shot.projectiles[0].damage.table[0].damage == doctest::Approx(10));
    CHECK(shot.projectiles[0].bullet.pierce == 2);
    CHECK(runtime.startReload(100));
    int observedCapacity = 0;
    runtime.tick(100, false, [&](gun::ReloadFeedRequest const& request) -> std::optional<gun::GunAmmo> {
        observedCapacity = request.capacity;
        return gun::GunAmmo{request.capacity, request.before.barrel};
    });
    CHECK(observedCapacity == 20);
    installed = {};
    runtime.setAttachments(installed);
    CHECK_FALSE(runtime.usesSilencedSound());
}
