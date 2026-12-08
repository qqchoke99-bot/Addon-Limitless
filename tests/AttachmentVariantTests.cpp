#include <doctest/doctest.h>
#include <filesystem>
#include "gun/AttachmentVariants.h"
#include "gun/RefitChange.h"
#include "pack/GunPackLoader.h"

using namespace tacz;
using namespace tacz::gun;
using namespace tacz::gun::refit;
using json = nlohmann::json;

namespace {

// Minimal in-memory NBT: a JSON tree where every object is a compound.
NbtReader reader(json const& root) {
    return [&root](std::vector<std::string> const& path, std::string const& key, int mode) -> json {
        auto node = &root;
        for (auto const& part : path) {
            if (!node->is_object() || !node->contains(part) || !(*node)[part].is_object()) return {};
            node = &(*node)[part];
        }
        if (!node->is_object() || !node->contains(key)) return {};
        auto const& value = (*node)[key];
        if (mode != 0) return value.is_object() ? json{} : value;
        if (value.is_object()) return 10;
        if (value.is_string()) return 8;
        if (value.is_number_integer()) return 3;
        return {};
    };
}

AttachmentTagTable tags() {
    return {
        {"fixture:allow_attachments/gun", {"#fixture:optics", "#fixture:adapter/risers", "fixture:direct_scope"}},
        {"fixture:allow_attachments/bare", {"fixture:direct_scope"}},
        {"fixture:optics", {"fixture:lens", "#fixture:more"}},
        {"fixture:more", {"fixture:red_dot", "#fixture:optics"}},
        {"fixture:adapter/risers", {"fixture:riser_low", "fixture:riser_high", "#fixture:adapter/nested", "fixture:riser_muzzle"}},
        {"fixture:adapter/nested", {"fixture:riser_mid", "#fixture:adapter/risers"}},
        {"fixture:rail_sights", {"fixture:mini_sight"}},
    };
}
adapter::Table adapters() {
    return {
        {"fixture:riser_low", {"SCOPE", {"fixture:mini_sight", "fixture:lens"}}},
        {"fixture:riser_mid", {"SCOPE", {"#fixture:rail_sights"}}},
        {"fixture:riser_high", {"SCOPE", {}}},
        {"fixture:riser_muzzle", {"MUZZLE", {"fixture:brake"}}},
    };
}

}

TEST_CASE("tag expansion matches Java AllowAttachmentTagMatcher") {
    auto table = tags();
    CHECK(allowsDirectAttachment("fixture:gun", "fixture:lens", table));
    CHECK(allowsDirectAttachment("fixture:gun", "fixture:red_dot", table)); // through the nested tag and a cycle
    CHECK(allowsDirectAttachment("fixture:gun", "fixture:direct_scope", table));
    CHECK_FALSE(allowsDirectAttachment("fixture:gun", "fixture:mini_sight", table));
    CHECK_FALSE(allowsDirectAttachment("fixture:unknown", "fixture:lens", table));
    CHECK(tagContains("fixture:optics", "fixture:red_dot", table));
    CHECK_FALSE(tagContains("fixture:optics", "fixture:direct_scope", table));
    CHECK_FALSE(tagContains("fixture:missing", "fixture:lens", table));
    CHECK_FALSE(tagContains("fixture:allow_attachments/gun", "fixture:direct_scope", table)); // gun roots are not tags
    CHECK_FALSE(tagContains("Bad:optics", "fixture:lens", table));
}

TEST_CASE("slot adapter availability follows the gun's adapter tags, in tag order, per slot type") {
    auto table = tags();
    auto rules = adapters();
    auto scope = adapter::available("fixture:gun", "SCOPE", table, rules);
    REQUIRE(scope.size() == 3);
    CHECK(scope[0] == "fixture:riser_low");
    CHECK(scope[1] == "fixture:riser_high");
    CHECK(scope[2] == "fixture:riser_mid");
    auto muzzle = adapter::available("fixture:gun", "MUZZLE", table, rules);
    REQUIRE(muzzle.size() == 1);
    CHECK(muzzle[0] == "fixture:riser_muzzle");
    CHECK(adapter::available("fixture:gun", "STOCK", table, rules).empty());
    CHECK(adapter::available("fixture:gun", "NONE", table, rules).empty());
    CHECK(adapter::available("fixture:bare", "SCOPE", table, rules).empty()); // no adapter tag in its allow list
    CHECK(adapter::available("fixture:nogun", "SCOPE", table, rules).empty());
    CHECK(adapter::available("fixture:gun", "SCOPE", table, rules, {64, 2}).empty()); // limits fail closed
}

TEST_CASE("an adapter allows what its list and tags allow and nothing else") {
    auto table = tags();
    auto rules = adapters();
    CHECK(adapter::allows(rules.at("fixture:riser_low"), "fixture:lens", table));
    CHECK(adapter::allows(rules.at("fixture:riser_low"), "fixture:mini_sight", table));
    CHECK_FALSE(adapter::allows(rules.at("fixture:riser_low"), "fixture:red_dot", table));
    CHECK(adapter::allows(rules.at("fixture:riser_mid"), "fixture:mini_sight", table)); // via "#fixture:rail_sights"
    CHECK_FALSE(adapter::allows(rules.at("fixture:riser_high"), "fixture:lens", table));
    CHECK_FALSE(adapter::allows(rules.at("fixture:riser_low"), "Bad:lens", table));
}

TEST_CASE("a selected adapter replaces the gun allow list for its slot; direct selection is unchanged") {
    auto table = tags();
    auto rules = adapters();
    json none = json::object();
    CHECK(adapter::allowsAttachment("fixture:gun", "SCOPE", "fixture:lens", reader(none), table, rules));
    CHECK_FALSE(adapter::allowsAttachment("fixture:gun", "SCOPE", "fixture:mini_sight", reader(none), table, rules));
    json low = {{"SlotAdapters", {{"SCOPE", "fixture:riser_low"}}}};
    CHECK(adapter::allowsAttachment("fixture:gun", "SCOPE", "fixture:mini_sight", reader(low), table, rules));
    CHECK(adapter::allowsAttachment("fixture:gun", "SCOPE", "fixture:lens", reader(low), table, rules));
    CHECK_FALSE(adapter::allowsAttachment("fixture:gun", "SCOPE", "fixture:direct_scope", reader(low), table, rules));
    CHECK_FALSE(adapter::allowsAttachment("fixture:gun", "SCOPE", "fixture:red_dot", reader(low), table, rules));
    // The adapter is per slot: MUZZLE still uses the gun's own list.
    CHECK(adapter::allowsAttachment("fixture:gun", "MUZZLE", "fixture:direct_scope", reader(low), table, rules));
    // A stored adapter the gun no longer offers is ignored (getSelectedAvailableSlotAdapter).
    json stale = {{"SlotAdapters", {{"SCOPE", "fixture:riser_muzzle"}}}};
    CHECK(adapter::allowsAttachment("fixture:gun", "SCOPE", "fixture:lens", reader(stale), table, rules));
    CHECK_FALSE(adapter::selectedFor("fixture:gun", "SCOPE", reader(stale), table, rules));
    json missing = {{"SlotAdapters", {{"SCOPE", "fixture:gone"}}}};
    CHECK_FALSE(adapter::selectedFor("fixture:gun", "SCOPE", reader(missing), table, rules));
    json wrongType = {{"SlotAdapters", {{"SCOPE", 5}}}};
    CHECK_FALSE(adapter::stored(reader(wrongType), "SCOPE"));
    CHECK_FALSE(adapter::stored(reader(none), "SCOPE"));
    CHECK(adapter::effective("fixture:gun", "SCOPE", "fixture:lens", reader(low), table, rules) == "fixture:riser_low");
    CHECK_FALSE(adapter::effective("fixture:gun", "SCOPE", "fixture:red_dot", reader(low), table, rules));
}

TEST_CASE("allowAttachment consults the adapter hook before the gun list") {
    auto table = tags();
    auto rules = adapters();
    AllowedAttachmentTypes allowed{"scope", "muzzle"};
    json low = {{"SlotAdapters", {{"SCOPE", "fixture:riser_low"}}}};
    auto hook = adapter::makeAdapterAllow(reader(low), table, rules);
    CHECK(allowAttachment("fixture:gun", "fixture:mini_sight", "SCOPE", table, &allowed, hook));
    CHECK_FALSE(allowAttachment("fixture:gun", "fixture:direct_scope", "SCOPE", table, &allowed, hook));
    CHECK(allowAttachment("fixture:gun", "fixture:direct_scope", "SCOPE", table, &allowed));
    CHECK_FALSE(allowAttachment("fixture:gun", "fixture:mini_sight", "SCOPE", table, &allowed));
    AllowedAttachmentTypes noScope{"muzzle"};
    CHECK_FALSE(allowAttachment("fixture:gun", "fixture:mini_sight", "SCOPE", table, &noScope, hook)); // type list still gates
}

TEST_CASE("variant selection applies by target id or target tag and sorts by sort") {
    auto table = tags();
    variant::Table variants{
        {"fixture:b_variant", {{"fixture:lens"}, {}, 5}},
        {"fixture:a_variant", {{}, {"fixture:optics"}, 5}},
        {"fixture:early", {{"fixture:lens"}, {}, 1}},
        {"fixture:other", {{"fixture:red_dot"}, {}, 0}},
        {"fixture:none", {{}, {}, 0}},
    };
    auto lens = variant::variantsFor(variants, "fixture:lens", table);
    REQUIRE(lens.size() == 3);
    CHECK(lens[0] == "fixture:early");
    CHECK(lens[1] == "fixture:a_variant"); // equal sort keeps id order
    CHECK(lens[2] == "fixture:b_variant");
    auto dot = variant::variantsFor(variants, "fixture:red_dot", table);
    REQUIRE(dot.size() == 2);
    CHECK(dot[0] == "fixture:other");
    CHECK(variant::variantsFor(variants, "fixture:direct_scope", table).empty());
    CHECK_FALSE(variant::appliesTo(variants.at("fixture:none"), "fixture:lens", table));
    CHECK_FALSE(variant::appliesTo(variants.at("fixture:early"), "Bad:lens", table));
}

TEST_CASE("the variant tag is read from the installed attachment's own tag") {
    json gun = {{"AttachmentSCOPE", {{"id", "tacz:attachment"}, {"Count", 1}, {"tag", {{"AttachmentId", "fixture:lens"}, {"Variant", "fixture:delta"}}}}}};
    CHECK(variant::stored(reader(gun), "SCOPE") == "fixture:delta");
    CHECK_FALSE(variant::stored(reader(gun), "MUZZLE"));
    json plain = {{"AttachmentSCOPE", {{"tag", {{"AttachmentId", "fixture:lens"}}}}}};
    CHECK_FALSE(variant::stored(reader(plain), "SCOPE"));
    json wrong = {{"AttachmentSCOPE", {{"tag", {{"Variant", 4}}}}}};
    CHECK_FALSE(variant::stored(reader(wrong), "SCOPE"));
}

TEST_CASE("set variant decision follows ClientMessageSetAttachmentVariant") {
    VariantFacts facts;
    facts.slot = {true, false, true, true, true};
    facts.requested = "fixture:delta"; facts.known = true; facts.applies = true; facts.installAllowed = true;
    CHECK(decideSetVariant(facts).accepted());
    CHECK(decideSetVariant(facts).write);
    auto same = facts; same.stored = "fixture:delta";
    CHECK(decideSetVariant(same).accepted()); CHECK_FALSE(decideSetVariant(same).write);
    auto bad = facts; bad.slot.locked = true; CHECK(decideSetVariant(bad).rejection == AttachmentRejection::Locked);
    bad = facts; bad.slot.isGun = false; CHECK(decideSetVariant(bad).rejection == AttachmentRejection::NotGun);
    bad = facts; bad.slot.present = false; CHECK(decideSetVariant(bad).rejection == AttachmentRejection::EmptySlot);
    bad = facts; bad.slot.typeAllowed = false; CHECK(decideSetVariant(bad).rejection == AttachmentRejection::EmptySlot);
    bad = facts; bad.known = false; CHECK(decideSetVariant(bad).rejection == AttachmentRejection::UnknownVariant);
    bad = facts; bad.applies = false; CHECK(decideSetVariant(bad).rejection == AttachmentRejection::VariantNotApplicable);
    bad = facts; bad.installAllowed = false; CHECK(decideSetVariant(bad).rejection == AttachmentRejection::AttachmentNotAllowed);
    auto clear = facts; clear.requested.clear(); clear.known = clear.applies = clear.installAllowed = false; clear.stored = "fixture:delta";
    CHECK(decideSetVariant(clear).accepted()); CHECK(decideSetVariant(clear).write);
    clear.stored.clear(); CHECK(decideSetVariant(clear).accepted()); CHECK_FALSE(decideSetVariant(clear).write);
    clear.slot.locked = true; CHECK(decideSetVariant(clear).rejection == AttachmentRejection::Locked);
}

TEST_CASE("set adapter decision follows ClientMessageSetSlotAdapter and never unloads") {
    AdapterFacts facts;
    facts.slot = {true, false, true, true, true};
    facts.requested = "fixture:riser_low"; facts.available = true; facts.allowsInstalled = true; facts.directAllowsInstalled = true;
    CHECK(decideSetAdapter(facts).accepted()); CHECK(decideSetAdapter(facts).write);
    auto bad = facts; bad.allowsInstalled = false; CHECK(decideSetAdapter(bad).rejection == AttachmentRejection::AdapterInUse);
    bad = facts; bad.available = false; CHECK(decideSetAdapter(bad).rejection == AttachmentRejection::AdapterNotAvailable);
    bad = facts; bad.slot.typeAllowed = false; CHECK(decideSetAdapter(bad).rejection == AttachmentRejection::TypeNotAllowed);
    bad = facts; bad.slot.locked = true; CHECK(decideSetAdapter(bad).rejection == AttachmentRejection::Locked);
    bad = facts; bad.slot.typeMatches = false; CHECK(decideSetAdapter(bad).rejection == AttachmentRejection::NotAttachment);
    auto empty = facts; empty.slot.present = false; empty.slot.typeMatches = false; empty.allowsInstalled = false;
    CHECK(decideSetAdapter(empty).accepted()); // an empty slot accepts any available adapter
    auto clear = facts; clear.requested.clear(); clear.stored = "fixture:riser_low";
    CHECK(decideSetAdapter(clear).accepted()); CHECK(decideSetAdapter(clear).write);
    clear.directAllowsInstalled = false;
    CHECK(decideSetAdapter(clear).rejection == AttachmentRejection::AdapterInUse); // would orphan the installed attachment
    clear.slot.present = false; clear.slot.typeMatches = false;
    CHECK(decideSetAdapter(clear).accepted());
    auto same = facts; same.stored = same.requested; CHECK_FALSE(decideSetAdapter(same).write);
}

TEST_CASE("laser colour follows Java: HSBtoRGB with brightness 1, opaque, default red") {
    CHECK(laser::encode(0, 1) == static_cast<int>(0xFFFF0000u));
    CHECK(laser::hsbToRgb(1.0f / 3.0f, 1, 1) == static_cast<int>(0xFF00FF00u));
    CHECK(laser::hsbToRgb(2.0f / 3.0f, 1, 1) == static_cast<int>(0xFF0000FFu));
    // The slider only produces multiples of 0.01, so a third becomes 0.33 (Java does the same).
    CHECK(laser::encode(1.0 / 3.0, 1) == laser::hsbToRgb(0.33f, 1, 1));
    CHECK(laser::encode(0.5, 1) == static_cast<int>(0xFF00FFFFu));
    CHECK(laser::encode(0.5, 0) == static_cast<int>(0xFFFFFFFFu));
    CHECK(laser::encode(0.0, 0.5) == static_cast<int>(0xFFFF8080u));
    CHECK(laser::encode(-3, 7) == laser::encode(0, 1)); // slider range clamp
    CHECK(laser::encode(0.504, 1) == laser::encode(0.5, 1)); // slider step 0.01
    CHECK(laser::sliderValue(0.456) == doctest::Approx(0.46));
    CHECK(laser::sliderValue(std::nan("")) == 0);
    auto red = laser::decode(0xFF0000);
    CHECK(red.hue == 0); CHECK(red.saturation == 1); CHECK(red.brightness == 1);
    auto green = laser::decode(static_cast<int>(0xFF00FF00u));
    CHECK(green.hue == doctest::Approx(1.0 / 3.0)); CHECK(green.saturation == 1);
    auto grey = laser::decode(0x808080);
    CHECK(grey.saturation == 0);
    CHECK(laser::rgb(static_cast<int>(0xFF123456u)) == 0x123456);
    CHECK(laser::normalize(0x123456) == static_cast<int>(0xFF123456u));
    CHECK(laser::normalize(0) == static_cast<int>(0xFF000000u));
    CHECK(laser::FallbackColor == 0xFF0000);
}

TEST_CASE("laser colour reads the IntTag and resolves stored, display default, red") {
    json gun = {{"LaserColor", 123}, {"AttachmentLASER", {{"tag", {{"LaserColor", -16711936}}}}}};
    CHECK(laser::stored(reader(gun), "") == 123);
    CHECK(laser::stored(reader(gun), "LASER") == -16711936);
    CHECK_FALSE(laser::stored(reader(gun), "SCOPE"));
    json wrong = {{"LaserColor", "red"}};
    CHECK_FALSE(laser::stored(reader(wrong), ""));
    auto config = laser::configOf({{"laser", {{"default_color", "#00FF00"}}}});
    REQUIRE(config);
    CHECK(config->defaultColor == static_cast<int>(0xFF00FF00u));
    CHECK(config->canEdit);
    CHECK(laser::configOf({{"laser", {{"can_edit", false}}}})->canEdit == false);
    CHECK(laser::configOf({{"laser", {{"default_color", "nonsense"}}}})->defaultColor == static_cast<int>(0xFFFFFFFFu));
    CHECK(laser::configOf({{"laser", {{"default_color", "0x123456"}}}})->defaultColor == static_cast<int>(0xFF123456u));
    CHECK(laser::configOf({{"laser", json::object()}})->defaultColor == static_cast<int>(0xFFFF0000u));
    CHECK_FALSE(laser::configOf(json::object()));
    CHECK(laser::resolve(7, config) == 7);
    CHECK(laser::resolve(std::nullopt, config) == static_cast<int>(0xFF00FF00u));
    CHECK(laser::resolve(std::nullopt, std::nullopt) == 0xFF0000);
    CHECK(laser::decodeInteger("#FF0000") == 0xFF0000);
    CHECK(laser::decodeInteger("-0x10") == -16);
    CHECK(laser::decodeInteger("010") == 8);
    CHECK_FALSE(laser::decodeInteger("12x"));
    CHECK_FALSE(laser::decodeInteger("0x"));
    CHECK_FALSE(laser::decodeInteger("99999999999"));
}

TEST_CASE("set laser colour decision: lock, target and editability are enforced by the server") {
    LaserFacts facts;
    facts.isGun = true; facts.targetPresent = true; facts.editable = true; facts.requested = 0x00FF00;
    CHECK(decideSetLaserColor(facts).accepted()); CHECK(decideSetLaserColor(facts).write);
    auto same = facts; same.hasStored = true; same.stored = static_cast<int32_t>(0xFF00FF00u);
    CHECK(decideSetLaserColor(same).accepted()); CHECK_FALSE(decideSetLaserColor(same).write);
    auto bad = facts; bad.locked = true; CHECK(decideSetLaserColor(bad).rejection == AttachmentRejection::Locked);
    bad = facts; bad.targetPresent = false; CHECK(decideSetLaserColor(bad).rejection == AttachmentRejection::EmptySlot);
    bad = facts; bad.editable = false; CHECK(decideSetLaserColor(bad).rejection == AttachmentRejection::NotEditable);
    bad = facts; bad.isGun = false; CHECK(decideSetLaserColor(bad).rejection == AttachmentRejection::NotGun);
}

#ifdef TACZ_PROJECT_DIR
namespace {
pack::GunPackRegistry const& defaultPack120() {
    static pack::GunPackRegistry registry;
    static std::vector<std::string> warnings;
    static bool loaded = [] {
        std::vector<std::unique_ptr<pack::PackSource>> sources;
        sources.push_back(pack::openFolderPack(std::filesystem::path(TACZ_PROJECT_DIR) /
            "_reference/TACZ-1.2.0/src/main/resources/assets/tacz/custom/tacz_default_gun"));
        registry.load(std::move(sources), [](auto const&) {}, [](std::string const& w) { warnings.push_back(w); });
        return true;
    }();
    (void)loaded;
    return registry;
}
pack::ResourceId id(char const* text) { return *pack::ResourceId::parse(text); }
}

TEST_CASE("TACZ 1.2.0 default pack: adapters and the variant load with Java's data") {
    auto const& packs = defaultPack120();
    CHECK(packs.slotAdapters().size() == 6);
    CHECK(packs.variants().size() == 0); // the shipped variant has no index file, only data and display
    auto const* low = packs.slotAdapter(id("tacz:riser_pistol_low"));
    REQUIRE(low);
    CHECK(low->slot == "SCOPE");
    CHECK(low->index.name == "tacz.slot_adapter.riser_pistol_low.name");
    CHECK(low->index.allowedAttachments == std::vector<std::string>{"#tacz:pistol_sight"});
    auto const* display = packs.slotAdapterDisplay(id("tacz:riser_pistol_high_adapter_display"));
    REQUIRE(display);
    REQUIRE(display->mountOffset);
    CHECK((*display->mountOffset)[1] == doctest::Approx(1.25));
    REQUIRE(packs.variantDisplay(id("tacz:deltapoint_rifle_display")));
    CHECK(packs.variantDisplay(id("tacz:deltapoint_rifle_display"))->variantMode == "replace");
}

TEST_CASE("TACZ 1.2.0 default pack: the AK-47 offers the rail and pistol risers for scopes only") {
    auto const& packs = defaultPack120();
    auto scope = packs.slotAdaptersFor(id("tacz:ak47"), "SCOPE");
    CHECK(scope.size() == 6);
    CHECK(packs.slotAdaptersFor(id("tacz:ak47"), "MUZZLE").empty());
    CHECK(packs.slotAdaptersFor(id("tacz:ak47"), "NONE").empty());
    // pistol_riser tag first, then rail_mid, exactly as listed in the allow file.
    REQUIRE(scope.size() == 6);
    CHECK(scope[0]->id == id("tacz:riser_pistol_low"));
    CHECK(scope[3]->id == id("tacz:riser_rail_mid"));
}

TEST_CASE("TACZ 1.2.0 default pack: with an adapter selected the slot accepts only what the adapter lists") {
    auto const& packs = defaultPack120();
    json none = json::object();
    json selected = {{"SlotAdapters", {{"SCOPE", "tacz:riser_rail_mid"}}}};
    auto scopeSight = [&](json const& gun) {
        // The first attachment of the adapter's own tag, "tacz:scope_sight".
        for (auto const& [attachment, entry] : packs.attachments()) {
            if (entry.index.type != "scope") continue;
            if (adapter::allowsAttachment("tacz:ak47", "SCOPE", attachment.toString(), reader(gun), packs.ruleTags(), packs.adapterRules()))
                return true;
        }
        return false;
    };
    CHECK(scopeSight(none));
    CHECK(scopeSight(selected));
    size_t direct = 0, withAdapter = 0;
    for (auto const& [attachment, entry] : packs.attachments()) {
        if (entry.index.type != "scope") continue;
        direct += adapter::allowsAttachment("tacz:ak47", "SCOPE", attachment.toString(), reader(none), packs.ruleTags(), packs.adapterRules());
        withAdapter += adapter::allowsAttachment("tacz:ak47", "SCOPE", attachment.toString(), reader(selected), packs.ruleTags(), packs.adapterRules());
    }
    CHECK(direct > 0);
    CHECK(withAdapter > 0);
    CHECK(withAdapter != direct);
}
#endif
