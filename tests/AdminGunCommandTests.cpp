#include <doctest/doctest.h>
#include "nbt/AdminGunEdit.h"
#include "gun/AttachmentExchange.h"
#include "gun/AttachmentInstall.h"
#include "gun/InventoryAmmoRules.h"
#include "gun/RefitChange.h"
#include "pack/ItemTooltip.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <thread>
#include <vector>

using namespace tacz;
namespace a=nbt::admin;
namespace {
bool edit(nlohmann::json& tag,a::Field field,std::int64_t value) {
    return a::applyEdit(tag,field,value,[](auto& data,std::string_view key,int n) { data[std::string(key)]=n; });
}
std::string source(char const* path) {
    std::ifstream in(std::filesystem::path(TACZ_PROJECT_DIR)/path);
    return {std::istreambuf_iterator<char>(in),{}};
}
}
TEST_CASE("Admin integer edits reject negatives and Java int overflow without mutation") {
    for (auto field:{a::Field::DummyAmmo,a::Field::HideFlags}) {
        for (std::int64_t value:{std::int64_t(INT64_MIN),std::int64_t(-2147483649LL),std::int64_t(-1LL),std::int64_t(2147483648LL),std::int64_t(INT64_MAX)}) {
            nlohmann::json tag={{"GunId","tacz:ak47"},{"DummyAmmo",7},{"HideFlags",3}};
            auto before=tag;
            CHECK_FALSE(a::makeEdit(field,value)); CHECK_FALSE(edit(tag,field,value)); CHECK(tag==before);
        }
    }
}
TEST_CASE("Admin writes zero and INT_MAX as Int values and preserves all unrelated NBT") {
    nlohmann::json initial={{"GunId","tacz:ak47"},{"MaxDummyAmmo",2},{"GunCurrentAmmoCount",17},
        {"HeatAmount",12.5},{"display",{{"Name","custom"},{"Lore",{"keep"}}}},
        {"Attachment",{{"scope","test:scope"}}},{"HideFlags",5},{"DummyAmmo",9}};
    for (auto field:{a::Field::DummyAmmo,a::Field::HideFlags}) for (int value:{0,1,30,2147483647}) {
        auto tag=initial; auto update=a::makeEdit(field,value); REQUIRE(update);
        CHECK(edit(tag,field,value)); CHECK(tag.at(std::string(update->key))==value);
        CHECK(tag.at(std::string(update->key)).is_number_integer());
        auto expected=initial; expected[std::string(update->key)]=value;
        CHECK(tag==expected); CHECK(tag["MaxDummyAmmo"]==2);
    }
}
TEST_CASE("Admin edits create tags replace prior numeric encodings and compose without loss") {
    nlohmann::json tag={{"GunId","tacz:ak47"},{"HideFlags",1.75}};
    CHECK(edit(tag,a::Field::DummyAmmo,0)); CHECK(tag.contains("DummyAmmo")); CHECK(tag["DummyAmmo"]==0);
    CHECK(edit(tag,a::Field::HideFlags,63)); CHECK(tag["HideFlags"].is_number_integer());
    CHECK(edit(tag,a::Field::DummyAmmo,2147483647)); CHECK(tag["HideFlags"]==63);
    CHECK(edit(tag,a::Field::HideFlags,0)); CHECK(tag["DummyAmmo"]==2147483647);
    CHECK(tag["GunId"]=="tacz:ak47"); CHECK_FALSE(tag.contains("MaxDummyAmmo"));
}
TEST_CASE("Admin HideFlags edit drives existing tooltip filtering for each Java bit") {
    pack::GunPackRegistry packs;
    std::vector<std::unique_ptr<pack::PackSource>> sources;
    sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_DEFAULT_PACK_DIR)));
    packs.load(std::move(sources),[](auto const&){},[](auto const&){});
    pack::ItemIdentity ak{pack::ItemKind::Gun,{"tacz","ak47"}};
    std::vector<std::string> sections={"从雨林","7.62x39","经验等级","护甲穿透","按下 Z","默认枪械包"};
    for (int mask:{0,1,2,4,8,16,32,63,64,2147483647}) {
        nlohmann::json tag={{"GunId","tacz:ak47"}}; REQUIRE(edit(tag,a::Field::HideFlags,mask));
        pack::TooltipState state; state.hideFlags=tag["HideFlags"].get<unsigned>();
        auto tooltip=pack::buildItemTooltip(packs,ak,"zh_CN",state);
        for (unsigned bit=0;bit<sections.size();++bit)
            CHECK((tooltip.text().find(sections[bit])!=std::string::npos)==((mask&(1<<bit))==0));
        CHECK(tooltip.ammoIcon.has_value()==((mask&2)==0));
    }
}
TEST_CASE("Admin DummyAmmo zero selects virtual reserve and reload consumes the edited value") {
    for (int amount:{0,1,30,2147483647}) {
        nlohmann::json tag={{"MaxDummyAmmo",2}}; REQUIRE(edit(tag,a::Field::DummyAmmo,amount));
        std::optional<int> dummy=tag["DummyAmmo"].get<int>();
        CHECK(gun::reserveAmmoCount(true,dummy,999)==amount);
        int extracted=gun::extractDummyAmmo(*dummy,30,std::nullopt);
        CHECK(extracted==std::min(amount,30)); CHECK(*dummy==amount-extracted);
        CHECK(tag["MaxDummyAmmo"]==2);
    }
}
TEST_CASE("Admin command production wiring retains selectors permission and existing inventory synchronization") {
    auto commands=source("src-server/server/ServerProbe.cpp");
    CHECK(commands.find("CommandPermissionLevel::GameDirectors")!=std::string::npos);
    CHECK(commands.find("CommandSelector<Actor> target; int value;")!=std::string::npos);
    CHECK(commands.find(".text(dummy ? \"dummy\" : \"hide_tooltip_part\")")!=std::string::npos);
    CHECK(commands.find("nbt::admin::makeEdit(field,params.value)")<commands.find("params.target.results(origin)"));
    CHECK(commands.find("nbt::editMainHandGun(*target,field,params.value)")!=std::string::npos);
    CHECK(commands.find("output.mSuccessCount=modified")!=std::string::npos);
    CHECK(commands.find("no living target holding a gun matched")!=std::string::npos);
    auto adapter=source("src/nbt/GunItem.cpp");
    CHECK(adapter.find("!target.isAlive()")!=std::string::npos);
    CHECK(adapter.find("target.hasCategory(ActorCategory::Mob)")!=std::string::npos);
    CHECK(adapter.find("item.isNull() || !readGun(item)")!=std::string::npos);
    CHECK(adapter.find("auto tag=item.mUserData->clone()")!=std::string::npos);
    CHECK(adapter.find("admin::applyEdit(*tag,field,value")!=std::string::npos);
    CHECK(adapter.find("data[std::string(key)]=IntTag{amount}")!=std::string::npos);
    CHECK(adapter.find("commitSelectedGunItem(player,item,reason)")!=std::string::npos);
    CHECK(adapter.find("commitSelectedGunItem(*player,item,\"admin-gun-edit\")")!=std::string::npos);
    CHECK(adapter.find("model::writeServerInventorySlot")!=std::string::npos);
    CHECK(adapter.find("recordSentInventorySlot")!=std::string::npos);
    CHECK(adapter.find("target.setCarriedItem(item)")!=std::string::npos);
    CHECK(adapter.find("static_cast<Mob&>(target).sendInventory(false)")!=std::string::npos);
    CHECK(source("src-client/client/ui/GunHud.cpp").find("gun->dummyAmmo")!=std::string::npos);
    CHECK(source("src/nbt/InventoryAmmo.h").find("if (item.dummyAmmo) return gun::extractDummyAmmo")!=std::string::npos);
}

TEST_CASE("Admin attachment_lock writes Byte 1/0, preserves unrelated NBT, and gates refit operations") {
    nlohmann::json initial = {
        {"GunId", "tacz:ak47"},
        {"DummyAmmo", 42},
        {"MaxDummyAmmo", 60},
        {"HideFlags", 3},
        {"HeatAmount", 12.5},
        {"AttachmentSCOPE", {{"id", "tacz:attachment"}, {"Count", 1}, {"tag", {{"AttachmentId", "tacz:scope_acog_ta31"}}}}}
    };
    auto makeReader = [](nlohmann::json const& tag) -> gun::NbtReader {
        return [&tag](std::vector<std::string> const& path, std::string const& key, int mode) -> nlohmann::json {
            if (!path.empty() || !tag.contains(key)) return {};
            auto const& v = tag.at(key);
            if (mode == 0) {
                if (key == "AttachmentLock" && v.is_number_integer()) return 1; // Tag::Byte
                if (v.is_string()) return 8;
                if (v.is_number_integer()) return 3;
                return 0;
            }
            return v;
        };
    };

    auto tag = initial;
    CHECK_FALSE(gun::hasAttachmentLock(makeReader(tag)));

    // Lock = true writes Byte(1) and preserves every other tag.
    a::applyAttachmentLock(tag, true, [](nlohmann::json& data, std::string_view key, std::int8_t value) {
        data[std::string(key)] = static_cast<int>(value);
    });
    CHECK(tag["AttachmentLock"] == 1);
    CHECK(gun::hasAttachmentLock(makeReader(tag)));
    auto expectedLocked = initial;
    expectedLocked["AttachmentLock"] = 1;
    CHECK(tag == expectedLocked);

    // Every refit decision rejects with AttachmentRejection::Locked when locked.
    gun::AttachmentExchangeInput refitIn;
    refitIn.inventorySize = 36;
    refitIn.gunSlot = 0;
    refitIn.isGun = true;
    refitIn.locked = gun::hasAttachmentLock(makeReader(tag));
    refitIn.selected = {1, true, "SCOPE"};
    refitIn.typeAllowed = true;
    refitIn.attachmentAllowed = true;
    refitIn.requestedType = "SCOPE";
    refitIn.current.present = true;
    refitIn.freeSlots = 1;
    CHECK(gun::decideAttachmentRefit(refitIn).rejection == gun::AttachmentRejection::Locked);
    CHECK(gun::decideAttachmentUnload(refitIn).rejection == gun::AttachmentRejection::Locked);

    gun::refit::SlotFacts slotFacts{true, refitIn.locked, true, true, true};
    CHECK(gun::refit::decideSetVariant({slotFacts, "tacz:v1", true, true, true, ""}).rejection == gun::AttachmentRejection::Locked);
    CHECK(gun::refit::decideSetAdapter({slotFacts, "tacz:a1", true, true, true, ""}).rejection == gun::AttachmentRejection::Locked);
    CHECK(gun::refit::decideSetLaserColor({true, refitIn.locked, true, true, false, 0, 0xFF0000}).rejection == gun::AttachmentRejection::Locked);

    // Lock = false writes Byte(0), preserves unrelated tags, and re-enables refit.
    a::applyAttachmentLock(tag, false, [](nlohmann::json& data, std::string_view key, std::int8_t value) {
        data[std::string(key)] = static_cast<int>(value);
    });
    CHECK(tag["AttachmentLock"] == 0);
    CHECK_FALSE(gun::hasAttachmentLock(makeReader(tag)));
    auto expectedUnlocked = initial;
    expectedUnlocked["AttachmentLock"] = 0;
    CHECK(tag == expectedUnlocked);

    refitIn.locked = gun::hasAttachmentLock(makeReader(tag));
    CHECK(gun::decideAttachmentRefit(refitIn).accepted());
    CHECK(gun::decideAttachmentUnload(refitIn).accepted());
    slotFacts.locked = refitIn.locked;
    CHECK(gun::refit::decideSetVariant({slotFacts, "tacz:v1", true, true, true, ""}).accepted());
    CHECK(gun::refit::decideSetAdapter({slotFacts, "tacz:a1", true, true, true, ""}).accepted());
    CHECK(gun::refit::decideSetLaserColor({true, refitIn.locked, true, true, false, 0, 0xFF0000}).accepted());
}

TEST_CASE("GunPackRegistry generation is globally monotonic across fresh instances and concurrent reloads") {
    pack::GunPackRegistry first;
    CHECK(first.generation() == 0);
    first.clear();
    auto g1 = first.generation();
    CHECK(g1 > 0);

    // A brand-new registry instance must still get a strictly larger generation on load/clear.
    pack::GunPackRegistry second;
    second.load({}, [](auto const&) {}, [](auto const&) {});
    auto g2 = second.generation();
    CHECK(g2 > g1);

    pack::GunPackRegistry third;
    third.clear();
    auto g3 = third.generation();
    CHECK(g3 > g2);

    // Multi-threaded clear/load produces strictly unique non-zero generations.
    constexpr int Threads = 4;
    constexpr int Iterations = 32;
    std::vector<std::vector<uint64_t>> results(Threads);
    std::vector<std::thread> workers;
    for (int t = 0; t < Threads; ++t) {
        workers.emplace_back([&, t] {
            results[t].reserve(Iterations);
            for (int i = 0; i < Iterations; ++i) {
                pack::GunPackRegistry reg;
                reg.clear();
                results[t].push_back(reg.generation());
            }
        });
    }
    for (auto& w : workers) w.join();
    std::set<uint64_t> unique;
    for (auto const& vec : results) {
        for (size_t i = 0; i < vec.size(); ++i) {
            CHECK(vec[i] > g3);
            if (i > 0) CHECK(vec[i] > vec[i - 1]);
            CHECK(unique.insert(vec[i]).second);
        }
    }
    CHECK(unique.size() == Threads * Iterations);
}

TEST_CASE("Attachment lock, reload, and streamlined /tacz command production wiring") {
    auto commands = source("src-server/server/ServerProbe.cpp");
    CHECK(commands.find("struct AttachmentLockParams { CommandSelector<Actor> target; bool locked; };") != std::string::npos);
    CHECK(commands.find(".text(\"attachment_lock\")") != std::string::npos);
    CHECK(commands.find("nbt::setMainHandAttachmentLock(*target, params.locked)") != std::string::npos);
    CHECK(commands.find(".text(\"reload\")") != std::string::npos);
    CHECK(commands.find("TaczMod::getInstance().reloadGunPacks()") != std::string::npos);
    CHECK(commands.find("nbt::onPackReload()") != std::string::npos);
    CHECK(commands.find("shooter::onPackReload()") != std::string::npos);
    CHECK(commands.find("net::ReloadGunPacksPacket{seq}.sendTo(target)") != std::string::npos);
    CHECK(commands.find("client::reload::markLocalSequence(seq)") != std::string::npos);
    CHECK(commands.find("client::reload::onPackReload()") != std::string::npos);
    CHECK(commands.find("Reloaded gun packs in {:.3f} ms") != std::string::npos);
    CHECK(commands.find("commands.tacz.reload.success") != std::string::npos);

    // Streamlined command surface: temporary give commands kept; obsolete commands removed.
    CHECK(commands.find(".text(\"give\").text(\"gun\")") != std::string::npos);
    CHECK(commands.find(".text(\"give\").text(\"ammo\")") != std::string::npos);
    CHECK(commands.find(".text(\"give\").text(\"attachment\")") != std::string::npos);
    CHECK(commands.find(".text(\"attach\")") == std::string::npos);
    CHECK(commands.find(".text(\"detach\")") == std::string::npos);
    CHECK(commands.find(".text(\"packs\")") == std::string::npos);
    CHECK(commands.find(".text(\"guns\")") == std::string::npos);
    CHECK(commands.find("struct AmmoParams") == std::string::npos);
    CHECK(commands.find("overload<AmmoParams>") == std::string::npos);
    CHECK(commands.find(".text(\"setgun\")") == std::string::npos);

    auto adapter = source("src/nbt/GunItem.cpp");
    CHECK(adapter.find("bool setMainHandAttachmentLock(Actor& target, bool locked)") != std::string::npos);
    CHECK(adapter.find("admin::applyAttachmentLock(*tag, locked") != std::string::npos);
    CHECK(adapter.find("ByteTag{value}") != std::string::npos);
    CHECK(adapter.find("commitSelectedGunItem(*player, item, \"admin-attachment-lock\")") != std::string::npos);

    // Reload snapshot ownership and packet contract.
    auto modHeader = source("src/mod/TaczMod.h");
    CHECK(modHeader.find("gunPacksSnapshot()") != std::string::npos);
    CHECK(modHeader.find("mRetiredPacks") != std::string::npos);
    CHECK(modHeader.find("memory_order_acquire") != std::string::npos);
    auto modCpp = source("src/mod/TaczMod.cpp");
    CHECK(modCpp.find("memory_order_release") != std::string::npos);
    CHECK(modCpp.find("mRetiredPacks.push_back") != std::string::npos);
    auto contract = source("src/net/PacketContract.cpp");
    CHECK(contract.find("ReloadGunPacksPacket::Side == PacketSide::Client && ReloadGunPacksPacket::Optional") != std::string::npos);
    auto clientReload = source("src-client/client/ClientReload.cpp");
    CHECK(clientReload.find("ClientThreadExecutor::getDefault().execute") != std::string::npos);
    CHECK(clientReload.find("refit::onPackReload()") != std::string::npos);
    CHECK(clientReload.find("anim::clear()") != std::string::npos);
    CHECK(clientReload.find("sound::clear()") != std::string::npos);
    CHECK(clientReload.find("holes::clear()") != std::string::npos);
    CHECK(clientReload.find("render::onPackReload()") != std::string::npos);
    CHECK(clientReload.find("hud::onPackReload()") != std::string::npos);
}
