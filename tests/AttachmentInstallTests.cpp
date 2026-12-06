#include <doctest/doctest.h>
#include "gun/AttachmentInstall.h"
#include "gun/AttachmentExchange.h"

namespace {
using namespace tacz::gun;
using json = nlohmann::json;

struct MemoryCompound {
    json data = json::object();
    std::map<std::string, int> types;
};

NbtReader reader(MemoryCompound const& root) {
    return [&root](auto const& path, std::string const& key, int mode) -> json {
        auto node = &root.data;
        std::string full;
        for (auto const& part : path) {
            if (!node->is_object() || !node->contains(part) || !(*node)[part].is_object()) return {};
            node = &(*node)[part]; full += part + '/';
        }
        if (!node->is_object() || !node->contains(key)) return {};
        auto const& value = (*node)[key];
        if (mode != 0) return value;
        if (auto type = root.types.find(full + key); type != root.types.end()) return type->second;
        if (value.is_object()) return 10;
        if (value.is_string()) return 8;
        if (value.is_number_integer()) return 3;
        return {};
    };
}

AttachmentNbtAccess<MemoryCompound> access(MemoryCompound& root) {
    return {reader(root), [&root](std::string const& key, MemoryCompound const& value) {
        root.data[key] = value.data;
        std::erase_if(root.types, [&](auto const& item) { return item.first.starts_with(key + '/'); });
        for (auto const& [path, type] : value.types) root.types[key + '/' + path] = type;
    }, [&root](std::string const& key, std::int8_t value) {
        root.data[key] = value; root.types[key] = 1;
    }, {{{"id", "minecraft:air"}, {"Count", 0}}, {{"Count", 1}}}};
}

AttachmentItemInfo<MemoryCompound> item(std::string type = "SCOPE") {
    return {true, std::move(type), {{{"id", "tacz:attachment"}, {"Count", 1},
        {"tag", {{"AttachmentId", "fixture:lens"}, {"ZoomNumber", 2}, {"LaserColor", 123},
                 {"Skin", "fixture:skin"}, {"UnknownLong", 1234567890123LL}, {"UnknownBytes", {1, 2, 3}}}}},
        {{"Count", 1}, {"tag/UnknownLong", 4}, {"tag/UnknownBytes", 7}}}};
}

AttachmentExchangeInput exchange() {
    return {36, 0, true, false, {true, false}, {5, true, "SCOPE"}, 1, true, true, "MUZZLE"};
}
}

TEST_CASE("Attachment allow types preserve exact enum aliases and null behavior") {
    for (auto const& names : AttachmentTypes) {
        for (auto raw : {names.serialized, names.constant}) {
            AllowedAttachmentTypes allowed{std::nullopt, std::string(raw)};
            CHECK(allowAttachmentType(&allowed, names.constant));
        }
    }
    AllowedAttachmentTypes empty, invalid{"Scope", "none", "unknown"};
    CHECK_FALSE(allowAttachmentType(nullptr, "SCOPE"));
    CHECK_FALSE(allowAttachmentType(&empty, "SCOPE"));
    for (auto type : {"SCOPE", "scope", "UNKNOWN", "", "NONE"}) CHECK_FALSE(allowAttachmentType(&invalid, type));
}

TEST_CASE("Attachment allow table expands direct nested unknown and cyclic tags") {
    AllowedAttachmentTypes allowed{"scope"};
    struct Case { AttachmentTagTable tags; bool expected; };
    for (auto const& test : std::vector<Case>{
        {{{"fixture:allow_attachments/gun", {"fixture:lens"}}}, true},
        {{{"fixture:allow_attachments/gun", {"#fixture:optics"}}, {"fixture:optics", {"fixture:lens"}}}, true},
        {{{"fixture:allow_attachments/gun", {"#fixture:a"}}, {"fixture:a", {"#fixture:b"}}, {"fixture:b", {"fixture:lens"}}}, true},
        {{{"fixture:allow_attachments/gun", {"#fixture:a"}}, {"fixture:a", {"#fixture:a", "fixture:lens"}}}, true},
        {{{"fixture:allow_attachments/gun", {"#fixture:a"}}, {"fixture:a", {"#fixture:b"}}, {"fixture:b", {"#fixture:a"}}}, false},
        {{{"fixture:allow_attachments/gun", {"#fixture:missing"}}}, false},
        {{{"fixture:allow_attachments/gun", {"#fixture:allow_attachments/other"}}, {"fixture:allow_attachments/other", {"fixture:lens"}}}, false},
        {{{"fixture:gun", {"fixture:lens"}}}, false}, {{}, false}}) {
        CHECK(allowAttachment("fixture:gun", "fixture:lens", "SCOPE", test.tags, &allowed) == test.expected);
    }
}

TEST_CASE("Attachment allow IDs use ResourceLocation namespace validation and case sensitivity") {
    AllowedAttachmentTypes allowed{"scope"};
    AttachmentTagTable tags{{"minecraft:allow_attachments/gun", {"lens", "#nested"}}, {"minecraft:nested", {"minecraft:other"}}};
    for (auto gunId : {"gun", ":gun", "minecraft:gun"}) {
        for (auto attachment : {"lens", ":lens", "minecraft:lens", "other"})
            CHECK(allowAttachment(gunId, attachment, "SCOPE", tags, &allowed));
    }
    for (auto attachment : {"Minecraft:lens", "minecraft:Lens", "fixture:lens", " lens", "minecraft:lens:bad"})
        CHECK_FALSE(allowAttachment("gun", attachment, "SCOPE", tags, &allowed));
    for (auto gunId : {"Gun", "Minecraft:gun", "fixture:gun", "gun "})
        CHECK_FALSE(allowAttachment(gunId, "lens", "SCOPE", tags, &allowed));
    CHECK(attachmentAllowKey(":gun") == "minecraft:allow_attachments/gun");
    CHECK_FALSE(attachmentAllowKey("Bad:gun"));
    AttachmentTagTable special{{"fixture:allow_attachments/gun", {"#fixture:allow_attachments/"}},
                               {"fixture:allow_attachments/", {"fixture:lens"}}};
    CHECK(allowAttachment("fixture:gun", "fixture:lens", "SCOPE", special, &allowed));
    CHECK_FALSE(allowAttachment("fixture:", "fixture:lens", "SCOPE", special, &allowed));
}

TEST_CASE("Attachment expansion bounds fail closed even after an early match") {
    AllowedAttachmentTypes allowed{"scope"};
    AttachmentTagTable tags{{"fixture:allow_attachments/gun", {"fixture:lens", "#fixture:a"}},
                            {"fixture:a", {"#fixture:b"}}, {"fixture:b", {"fixture:lens"}}};
    CHECK(allowAttachment("fixture:gun", "fixture:lens", "SCOPE", tags, &allowed, {}, {2, 4}));
    for (auto limits : {AttachmentExpansionLimits{1, 4}, {2, 3}, {0, 4096}, {64, 0}})
        CHECK_FALSE(allowAttachment("fixture:gun", "fixture:lens", "SCOPE", tags, &allowed, {}, limits));
    AttachmentTagTable deep{{"fixture:allow_attachments/gun", {"#fixture:t0"}}};
    for (int i = 0; i < 65; ++i) deep["fixture:t" + std::to_string(i)] = {"#fixture:t" + std::to_string(i + 1)};
    deep["fixture:t65"] = {"fixture:lens"};
    CHECK_FALSE(allowAttachment("fixture:gun", "fixture:lens", "SCOPE", deep, &allowed));
    CHECK(allowAttachment("fixture:gun", "fixture:lens", "SCOPE", deep, &allowed, {}, {66, 100}));
    AttachmentTagTable broad{{"fixture:allow_attachments/gun", std::vector<std::string>(4097, "fixture:lens")}};
    CHECK_FALSE(allowAttachment("fixture:gun", "fixture:lens", "SCOPE", broad, &allowed));
}

TEST_CASE("Attachment adapter seam overrides the base table only when an adapter result exists") {
    AllowedAttachmentTypes allowed{"scope", "NONE"};
    AttachmentTagTable tags{{"fixture:allow_attachments/gun", {"fixture:lens"}}};
    int calls = 0;
    AdapterAllow adapter = [&](auto gun, auto type, auto id) -> std::optional<bool> {
        ++calls; CHECK(gun == "fixture:gun"); CHECK(type == "SCOPE"); CHECK(id == "fixture:lens"); return false;
    };
    CHECK_FALSE(allowAttachment("fixture:gun", "fixture:lens", "SCOPE", tags, &allowed, adapter));
    CHECK(calls == 1);
    CHECK(allowAttachment("fixture:gun", "fixture:lens", "SCOPE", tags, &allowed));
    CHECK(allowAttachment("fixture:gun", "fixture:lens", "SCOPE", tags, &allowed,
                         [](auto, auto, auto) -> std::optional<bool> { return std::nullopt; }));
    CHECK(allowAttachment("fixture:gun", "fixture:lens", "SCOPE", {}, &allowed,
                         [](auto, auto, auto) -> std::optional<bool> { return true; }));
    for (auto type : {"MUZZLE", "NONE", "scope", "UNKNOWN"})
        CHECK_FALSE(allowAttachment("fixture:gun", "fixture:lens", type, tags, &allowed, adapter));
    CHECK_FALSE(allowAttachment("Bad:gun", "fixture:lens", "SCOPE", tags, &allowed, adapter));
    CHECK_FALSE(allowAttachment("fixture:gun", "Bad:lens", "SCOPE", tags, &allowed, adapter));
    CHECK(calls == 1);
}

TEST_CASE("Attachment install and unload preserve complete typed stack and empty slot key") {
    AllowedAttachmentTypes allowed{"scope"};
    MemoryCompound root{{{"OtherGunTag", "keep"}}, {}};
    auto nbt = access(root); auto attachment = item(); auto before = attachment.serializedStack;
    CHECK(getAttachmentId(&allowed, nbt.read, "SCOPE") == EmptyAttachment);
    REQUIRE(installAttachment(nbt, "SCOPE", attachment, true) == AttachmentWriteResult::Written);
    CHECK(root.data["AttachmentSCOPE"] == before.data);
    for (auto const& [path, type] : before.types) CHECK(root.types["AttachmentSCOPE/" + path] == type);
    CHECK(root.data["OtherGunTag"] == "keep");
    CHECK(getAttachmentId(&allowed, nbt.read, "SCOPE") == "fixture:lens");
    CHECK(getAttachment(&allowed, nbt.read, "SCOPE") == "fixture:lens");
    attachment.serializedStack.data["tag"]["ZoomNumber"] = 9;
    CHECK(root.data["AttachmentSCOPE"]["tag"]["ZoomNumber"] == 2);
    REQUIRE(unloadAttachment(nbt, "SCOPE", &allowed) == AttachmentWriteResult::Written);
    REQUIRE(root.data.contains("AttachmentSCOPE"));
    CHECK(root.data["AttachmentSCOPE"] == nbt.emptyStack.data);
    CHECK(root.types["AttachmentSCOPE/Count"] == 1);
    CHECK_FALSE(root.types.contains("AttachmentSCOPE/tag/UnknownLong"));
    CHECK(getAttachmentId(&allowed, nbt.read, "SCOPE") == EmptyAttachment);
    CHECK(getAttachment(&allowed, nbt.read, "SCOPE") == EmptyAttachment);
    CHECK(unloadAttachment(nbt, "SCOPE", &allowed) == AttachmentWriteResult::Written);
}

TEST_CASE("Attachment write rejections are atomic and validate trusted actual type") {
    MemoryCompound root; auto nbt = access(root); auto attachment = item();
    CHECK(installAttachment(nbt, "SCOPE", attachment, false) == AttachmentWriteResult::Denied);
    attachment.isAttachment = false;
    CHECK(installAttachment(nbt, "SCOPE", attachment, true) == AttachmentWriteResult::NotAttachment);
    attachment.isAttachment = true;
    CHECK(installAttachment(nbt, "MUZZLE", attachment, true) == AttachmentWriteResult::TypeMismatch);
    for (auto type : {"NONE", "scope", "UNKNOWN"}) {
        attachment.type = type;
        CHECK(installAttachment(nbt, type, attachment, true) == AttachmentWriteResult::InvalidType);
    }
    AllowedAttachmentTypes allowed{"scope"};
    CHECK(unloadAttachment(nbt, "MUZZLE", &allowed) == AttachmentWriteResult::Denied);
    CHECK(unloadAttachment(nbt, "SCOPE", nullptr) == AttachmentWriteResult::Denied);
    nbt.writeCompound = {}; attachment = item();
    CHECK(installAttachment(nbt, "SCOPE", attachment, true) == AttachmentWriteResult::MissingWriter);
    CHECK(unloadAttachment(nbt, "SCOPE", &allowed) == AttachmentWriteResult::MissingWriter);
    CHECK(root.data.empty());
}

TEST_CASE("Attachment NBT writes all real types and leaves other slots alone") {
    AllowedAttachmentTypes allowed{"scope", "muzzle", "stock", "grip", "laser", "extended_mag"};
    MemoryCompound root; auto nbt = access(root);
    for (auto const& names : AttachmentTypes) {
        if (names.constant == "NONE") continue;
        auto attachment = item(std::string(names.constant));
        CHECK(installAttachment(nbt, names.constant, attachment, true) == AttachmentWriteResult::Written);
        CHECK(getAttachmentId(&allowed, nbt.read, names.constant) == "fixture:lens");
    }
    CHECK(root.data.size() == 6);
    CHECK(unloadAttachment(nbt, "SCOPE", &allowed) == AttachmentWriteResult::Written);
    CHECK(getAttachmentId(&allowed, nbt.read, "MUZZLE") == "fixture:lens");
}

TEST_CASE("Attachment lock requires byte type and writes byte zero or one") {
    MemoryCompound root; auto nbt = access(root);
    CHECK_FALSE(hasAttachmentLock(nbt.read)); CHECK_FALSE(hasAttachmentLock({}));
    for (bool locked : {true, false, true}) {
        CHECK(setAttachmentLock(nbt, locked)); CHECK(hasAttachmentLock(nbt.read) == locked);
        CHECK(root.types["AttachmentLock"] == 1); CHECK(root.data["AttachmentLock"] == (locked ? 1 : 0));
    }
    for (int value : {-128, -1, 0, 1, 127}) {
        root.data["AttachmentLock"] = value; CHECK(hasAttachmentLock(nbt.read) == (value != 0));
    }
    for (int wrongType : {3, 8, 10}) { root.types["AttachmentLock"] = wrongType; CHECK_FALSE(hasAttachmentLock(nbt.read)); }
    nbt.writeByte = {}; CHECK_FALSE(setAttachmentLock(nbt, false));
}

TEST_CASE("Attachment refit rejects each invalid input without an action") {
    struct Case { std::function<void(AttachmentExchangeInput&)> change; AttachmentRejection reason; };
    for (auto const& test : std::vector<Case>{
        {[](auto& in) { in.gunSlot = -1; }, AttachmentRejection::BadSlotIndex},
        {[](auto& in) { in.gunSlot = 36; }, AttachmentRejection::BadSlotIndex},
        {[](auto& in) { in.selected.slot = -1; }, AttachmentRejection::BadSlotIndex},
        {[](auto& in) { in.selected.slot = 36; }, AttachmentRejection::BadSlotIndex},
        {[](auto& in) { in.inventorySize = 0; }, AttachmentRejection::BadSlotIndex},
        {[](auto& in) { in.isGun = false; }, AttachmentRejection::NotGun},
        {[](auto& in) { in.locked = true; }, AttachmentRejection::Locked},
        {[](auto& in) { in.selected.isAttachment = false; }, AttachmentRejection::NotAttachment},
        {[](auto& in) { in.selected.slot = in.gunSlot; }, AttachmentRejection::SameInventorySlot},
        {[](auto& in) { in.typeAllowed = false; }, AttachmentRejection::TypeNotAllowed},
        {[](auto& in) { in.selected.type = "NONE"; }, AttachmentRejection::TypeNotAllowed},
        {[](auto& in) { in.attachmentAllowed = false; }, AttachmentRejection::AttachmentNotAllowed}}) {
        auto in = exchange(); test.change(in); auto out = decideAttachmentRefit(in);
        CHECK(out.rejection == test.reason); CHECK_FALSE(out.accepted());
        CHECK(out.action == AttachmentExchangeAction::None); CHECK(out.sourceSlot == -1);
    }
}

TEST_CASE("Attachment refit uses real type and returns old stack to the selected source even when inventory is full") {
    for (bool present : {false, true}) for (bool virtualMarked : {false, true}) for (int free : {0, 1}) {
        auto in = exchange(); in.current = {present, virtualMarked}; in.freeSlots = free;
        auto out = decideAttachmentRefit(in);
        REQUIRE(out.accepted()); CHECK(out.type == "SCOPE"); CHECK(out.sourceSlot == 5);
        CHECK(out.action == (present && !virtualMarked ? AttachmentExchangeAction::InstallAndReturnOldToSource
                                                      : AttachmentExchangeAction::InstallAndClearSource));
    }
}

TEST_CASE("Attachment unload rejects invalid input before any inventory or gun mutation") {
    struct Case { std::function<void(AttachmentExchangeInput&)> change; AttachmentRejection reason; };
    for (auto const& test : std::vector<Case>{
        {[](auto& in) { in.gunSlot = -1; }, AttachmentRejection::BadSlotIndex},
        {[](auto& in) { in.gunSlot = 36; }, AttachmentRejection::BadSlotIndex},
        {[](auto& in) { in.isGun = false; }, AttachmentRejection::NotGun},
        {[](auto& in) { in.locked = true; }, AttachmentRejection::Locked},
        {[](auto& in) { in.typeAllowed = false; }, AttachmentRejection::TypeNotAllowed},
        {[](auto& in) { in.requestedType = "none"; }, AttachmentRejection::TypeNotAllowed},
        {[](auto& in) { in.current.present = false; }, AttachmentRejection::EmptySlot},
        {[](auto& in) { in.freeSlots = 0; }, AttachmentRejection::NoFreeSlot}}) {
        auto in = exchange(); test.change(in); auto out = decideAttachmentUnload(in);
        CHECK(out.rejection == test.reason); CHECK_FALSE(out.accepted()); CHECK(out.action == AttachmentExchangeAction::None);
    }
}

TEST_CASE("Attachment unload clears virtual old stack without inventory space and returns real stacks only with space") {
    for (bool virtualMarked : {false, true}) for (int free : {0, 1}) {
        auto in = exchange(); in.current.virtualMarked = virtualMarked; in.freeSlots = free;
        auto out = decideAttachmentUnload(in);
        CHECK(out.accepted() == (virtualMarked || free > 0));
        if (out.accepted()) {
            CHECK(out.type == "MUZZLE");
            CHECK(out.action == (virtualMarked ? AttachmentExchangeAction::ClearVirtual : AttachmentExchangeAction::UnloadToInventory));
        }
    }
}

TEST_CASE("Attachment decisions preserve explicit check precedence for simultaneous failures") {
    auto in = exchange(); in.gunSlot = -1; in.isGun = false; in.locked = true;
    in.selected.isAttachment = false; in.typeAllowed = false; in.attachmentAllowed = false; in.current.present = false; in.freeSlots = 0;
    CHECK(decideAttachmentRefit(in).rejection == AttachmentRejection::BadSlotIndex);
    CHECK(decideAttachmentUnload(in).rejection == AttachmentRejection::BadSlotIndex);
    in.gunSlot = 0;
    CHECK(decideAttachmentRefit(in).rejection == AttachmentRejection::NotGun);
    CHECK(decideAttachmentUnload(in).rejection == AttachmentRejection::NotGun);
    in.isGun = true;
    CHECK(decideAttachmentRefit(in).rejection == AttachmentRejection::Locked);
    CHECK(decideAttachmentUnload(in).rejection == AttachmentRejection::Locked);
    in.locked = false;
    CHECK(decideAttachmentRefit(in).rejection == AttachmentRejection::NotAttachment);
    CHECK(decideAttachmentUnload(in).rejection == AttachmentRejection::TypeNotAllowed);
    in.selected.isAttachment = true;
    CHECK(decideAttachmentRefit(in).rejection == AttachmentRejection::TypeNotAllowed);
    in.typeAllowed = true;
    CHECK(decideAttachmentRefit(in).rejection == AttachmentRejection::AttachmentNotAllowed);
    CHECK(decideAttachmentUnload(in).rejection == AttachmentRejection::EmptySlot);
}
