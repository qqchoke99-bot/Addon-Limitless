// M7 — refit (attachment install/unload) tests.
//
// On Android there is no server to ask, so `refit::installFromInventory` /
// `unloadToInventory` take the decision locally. They must still obey every guard the
// Windows mod's `ClientMessageRefitGun` applies: the slot must exist on the gun, the
// attachment's real type must match the slot, the gun's allow list (with any selected
// slot adapter) must accept it, and a locked gun must refuse. These tests drive that
// against the real default pack, plus the NBT round trip the bridge relies on.

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

#include "gun/AttachmentExchange.h"
#include "gun/Refit.h"
#include "pack/GunPackLoader.h"

#ifdef TACZ_GUNPACK_DIR

namespace {

namespace refit = tacz::gun::refit;
using tacz::gun::AttachmentRejection;

// The pack index stores the serialized type name ("scope"); the rules use "SCOPE".
bool isType(tacz::pack::AttachmentIndexData const& index, std::string const& constant) {
    if (index.type.size() != constant.size()) {
        // Different lengths cannot match, but compare anyway for clarity.
    }
    std::string lowered = index.type;
    for (auto& c : lowered) c = static_cast<char>((c >= 'A' && c <= 'Z') ? c + 32 : c);
    std::string wanted = constant;
    for (auto& c : wanted) c = static_cast<char>((c >= 'A' && c <= 'Z') ? c + 32 : c);
    return lowered == wanted;
}

struct Fixture {
    tacz::pack::GunPackRegistry                          registry;
    std::vector<std::unique_ptr<tacz::pack::PackSource>> sources;

    Fixture() {
        sources.push_back(tacz::pack::openFolderPack(std::filesystem::path{ TACZ_GUNPACK_DIR }));
        registry.load(std::move(sources), [](auto const&) {}, [](auto const&) {});
    }

    [[nodiscard]] tacz::pack::GunEntry const& gun(std::string const& path) {
        auto it = registry.gun(tacz::pack::ResourceId{ "tacz", path });
        REQUIRE(it != nullptr);
        return *it;
    }

    // The first pack attachment of `type` that this gun actually accepts.
    [[nodiscard]] std::optional<tacz::pack::ResourceId> allowedAttachment(std::string const& gunPath,
        std::string const& type) {
        auto const& entry = gun(gunPath);
        for (auto const& [id, attachment] : registry.attachments()) {
            if (!isType(attachment.index, type) || attachment.index.hidden) continue;
            auto installed = refit::installFromInventory(registry, entry.id, entry.data, {}, type, id);
            if (installed.ok) return id;
        }
        return std::nullopt;
    }
};

} // namespace

TEST_CASE("An empty gun refuses to unload nothing") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto outcome = refit::unloadToInventory(fixture.registry, entry.id, nlohmann::json::object(), "SCOPE");
    CHECK_FALSE(outcome.ok);
    CHECK(outcome.rejection == AttachmentRejection::EmptySlot);
    CHECK(outcome.changed == false);
}

TEST_CASE("An attachment the gun accepts installs into its slot") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto scope = fixture.allowedAttachment("ak47", "SCOPE");
    REQUIRE(scope.has_value());

    auto outcome = refit::installFromInventory(fixture.registry, entry.id, entry.data,
        nlohmann::json::object(), "SCOPE", *scope);
    REQUIRE(outcome.ok);
    CHECK(outcome.changed);
    CHECK(outcome.type == "SCOPE");
    CHECK(outcome.installed == scope->toString());
    CHECK(outcome.returned.empty());

    // The committed NBT reads back as the installed attachment.
    CHECK(refit::installedAttachment(outcome.gunNbt, "SCOPE") == scope->toString());
    CHECK(refit::installedAttachment(outcome.gunNbt, "MUZZLE").empty());
}

TEST_CASE("The type comes from the registry, not from the caller") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto scope = fixture.allowedAttachment("ak47", "SCOPE");
    REQUIRE(scope.has_value());

    // Claiming the scope is a MUZZLE must be refused: the registry says otherwise.
    auto outcome = refit::installFromInventory(fixture.registry, entry.id, entry.data,
        nlohmann::json::object(), "MUZZLE", *scope);
    CHECK_FALSE(outcome.ok);
    CHECK(outcome.rejection == AttachmentRejection::TypeNotAllowed);
}

TEST_CASE("An attachment the gun's allow list rejects is refused") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");

    // Find an attachment of a slot the AK does not accept at all.
    std::optional<tacz::pack::ResourceId> rejected;
    for (auto const& [id, attachment] : fixture.registry.attachments()) {
        if (attachment.index.hidden) continue;
        if (!isType(attachment.index, "SCOPE")) continue;
        auto outcome = refit::installFromInventory(fixture.registry, entry.id, entry.data,
            nlohmann::json::object(), "SCOPE", id);
        if (!outcome.ok) {
            rejected = id;
            break;
        }
    }
    if (!rejected) return; // this pack allows every scope on the AK
    auto outcome = refit::installFromInventory(fixture.registry, entry.id, entry.data,
        nlohmann::json::object(), "SCOPE", *rejected);
    CHECK_FALSE(outcome.ok);
    CHECK(outcome.rejection == AttachmentRejection::AttachmentNotAllowed);
}

TEST_CASE("Replacing an attachment returns the previous one to the inventory") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");

    // Collect two scopes the gun accepts.
    std::vector<tacz::pack::ResourceId> scopes;
    for (auto const& [id, attachment] : fixture.registry.attachments()) {
        if (!isType(attachment.index, "SCOPE") || attachment.index.hidden) continue;
        if (refit::installFromInventory(fixture.registry, entry.id, entry.data,
                nlohmann::json::object(), "SCOPE", id).ok) {
            scopes.push_back(id);
        }
        if (scopes.size() == 2) break;
    }
    if (scopes.size() < 2) return;

    auto first = refit::installFromInventory(fixture.registry, entry.id, entry.data,
        nlohmann::json::object(), "SCOPE", scopes[0]);
    REQUIRE(first.ok);
    auto second = refit::installFromInventory(fixture.registry, entry.id, entry.data,
        first.gunNbt, "SCOPE", scopes[1]);
    REQUIRE(second.ok);
    CHECK(second.returned == scopes[0].toString());
    CHECK(refit::installedAttachment(second.gunNbt, "SCOPE") == scopes[1].toString());
}

TEST_CASE("Unloading writes an empty stack and reports what to give back") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto scope = fixture.allowedAttachment("ak47", "SCOPE");
    REQUIRE(scope.has_value());

    auto installed = refit::installFromInventory(fixture.registry, entry.id, entry.data,
        nlohmann::json::object(), "SCOPE", *scope);
    REQUIRE(installed.ok);

    auto unloaded = refit::unloadToInventory(fixture.registry, entry.id, installed.gunNbt, "SCOPE");
    REQUIRE(unloaded.ok);
    CHECK(unloaded.returned == scope->toString());
    CHECK(refit::installedAttachment(unloaded.gunNbt, "SCOPE").empty());

    // The slot stack is the explicit empty item, not a missing key.
    REQUIRE(unloaded.gunNbt.contains("AttachmentSCOPE"));
    CHECK(unloaded.gunNbt.at("AttachmentSCOPE").at("Count").get<int>() == 0);
}

TEST_CASE("A locked gun refuses both installing and unloading") {
    Fixture fixture;
    auto const& entry = fixture.gun("ak47");
    auto scope = fixture.allowedAttachment("ak47", "SCOPE");
    REQUIRE(scope.has_value());

    nlohmann::json locked = nlohmann::json::object();
    locked["AttachmentLock"] = true;

    auto install = refit::installFromInventory(fixture.registry, entry.id, entry.data,
        locked, "SCOPE", *scope);
    CHECK_FALSE(install.ok);
    CHECK(install.rejection == AttachmentRejection::Locked);

    auto installed = refit::installFromInventory(fixture.registry, entry.id, entry.data,
        nlohmann::json::object(), "SCOPE", *scope);
    REQUIRE(installed.ok);
    installed.gunNbt["AttachmentLock"] = true;
    auto unload = refit::unloadToInventory(fixture.registry, entry.id, installed.gunNbt, "SCOPE");
    CHECK_FALSE(unload.ok);
    CHECK(unload.rejection == AttachmentRejection::Locked);
}

TEST_CASE("Slot write helpers keep one stack per slot") {
    nlohmann::json nbt = nlohmann::json::object();
    CHECK(refit::writeSlot(nbt, "LASER", tacz::pack::ResourceId{ "tacz", "laser_peq15" }));
    CHECK(refit::installedAttachment(nbt, "LASER") == "tacz:laser_peq15");
    CHECK(refit::writeSlot(nbt, "LASER", tacz::pack::ResourceId{ "tacz", "laser_bdx1" }));
    CHECK(refit::installedAttachment(nbt, "LASER") == "tacz:laser_bdx1");
    CHECK(refit::clearSlot(nbt, "LASER"));
    CHECK(refit::installedAttachment(nbt, "LASER").empty());

    // Unknown slots are refused rather than creating stray keys.
    CHECK_FALSE(refit::writeSlot(nbt, "NONE", tacz::pack::ResourceId{ "tacz", "x" }));
    CHECK_FALSE(refit::writeSlot(nbt, "BOGUS", tacz::pack::ResourceId{ "tacz", "x" }));
}

TEST_CASE("Every refusal has a readable message") {
    using tacz::gun::AttachmentRejection;
    for (auto rejection : { AttachmentRejection::NotGun, AttachmentRejection::Locked,
             AttachmentRejection::NotAttachment, AttachmentRejection::TypeNotAllowed,
             AttachmentRejection::AttachmentNotAllowed, AttachmentRejection::EmptySlot,
             AttachmentRejection::AdapterInUse }) {
        auto const* message = refit::rejectionMessage(rejection);
        REQUIRE(message != nullptr);
        CHECK(std::string(message).size() > 2);
        CHECK(std::string(message) != "Refused");
    }
}

#endif // TACZ_GUNPACK_DIR
