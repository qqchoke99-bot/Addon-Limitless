#include <doctest/doctest.h>
#include <ostream>
#include <string_view>
#include "model/ArmSkinRules.h"
#include "model/SkinHandleRules.h"

using namespace tacz::model;
namespace {
SkinHandleEvidence ready(SkinTextureResourceKind kind = SkinTextureResourceKind::Direct) {
    SkinHandleEvidence e;
    e.attempted = e.textureObjectPresent = e.dataRetained = e.descriptorValid = e.loaded = true;
    e.missing = false; e.loadRaw = 2; e.outerTrackerRaw = e.resolvedTrackerRaw = 1;
    e.outerHeaderRead = e.outerBlockPresent = e.outerBlockRetained = e.outerTrackerRead = true;
    e.resourcePointerRead = e.resourcePresent = e.resourceReadable = e.variantRead = true; e.resourceKind = kind;
    e.resolvedHeaderRead = e.resolvedBlockPresent = e.resolvedBlockRetained = e.resolvedTrackerRead = true;
    e.resolvedResourceRead = e.resolvedResourcePresent = true;
    e.copySucceeded = e.copyIdentityMatches = e.handleConstructed = true;
    return e;
}
}

TEST_CASE("Skin handle: every common gate reports its exact first incomplete step") {
    struct Row { bool SkinHandleEvidence::* field; char const* reason; };
    for (auto row : {Row{&SkinHandleEvidence::attempted, "not-attempted"},
        Row{&SkinHandleEvidence::textureObjectPresent, "color-data-absent"},
        Row{&SkinHandleEvidence::dataRetained, "color-data-retain-failed"},
        Row{&SkinHandleEvidence::descriptorValid, "color-descriptor-invalid"},
        Row{&SkinHandleEvidence::loaded, "color-load-pending"},
        Row{&SkinHandleEvidence::outerHeaderRead, "client-block-header-unreadable"},
        Row{&SkinHandleEvidence::outerBlockPresent, "client-block-absent"},
        Row{&SkinHandleEvidence::outerBlockRetained, "client-block-retain-failed"},
        Row{&SkinHandleEvidence::outerTrackerRead, "client-tracker-unreadable"},
        Row{&SkinHandleEvidence::resourcePointerRead, "client-resource-pointer-unreadable"},
        Row{&SkinHandleEvidence::resourcePresent, "client-resource-absent"},
        Row{&SkinHandleEvidence::resourceReadable, "client-resource-unreadable"},
        Row{&SkinHandleEvidence::variantRead, "variant-unreadable"},
        Row{&SkinHandleEvidence::copySucceeded, "client-copy-failed"},
        Row{&SkinHandleEvidence::copyIdentityMatches, "client-copy-identity-changed"},
        Row{&SkinHandleEvidence::handleConstructed, "handle-not-constructed"}}) {
        auto e = ready(); e.*row.field = false;
        CHECK(std::string_view(skinHandleRejection(e)) == row.reason);
    }
    auto e = ready(); e.missing = true;
    CHECK(std::string_view(skinHandleRejection(e)) == "color-missing");
    CHECK(skinHandleRejection(ready()) == nullptr);
}

TEST_CASE("Skin handle: raw tracker bytes never bypass validity on either resource layer") {
    for (uint8_t raw : {0, 1, 2, 255}) {
        auto e = ready(); e.outerTrackerRaw = raw;
        if (raw == 1) CHECK(skinHandleRejection(e) == nullptr);
        else CHECK(std::string_view(skinHandleRejection(e)) == "client-tracker-invalid");
        e = ready(SkinTextureResourceKind::Resolved); e.resolvedTrackerRaw = raw;
        if (raw == 1) CHECK(skinHandleRejection(e) == nullptr);
        else CHECK(std::string_view(skinHandleRejection(e)) == "resolved-tracker-invalid");
    }
}

TEST_CASE("Skin handle: resolved resources need their own block tracker and resource") {
    struct Row { bool SkinHandleEvidence::* field; char const* reason; };
    for (auto row : {Row{&SkinHandleEvidence::resolvedHeaderRead, "resolved-block-header-unreadable"},
        Row{&SkinHandleEvidence::resolvedBlockPresent, "resolved-block-absent"},
        Row{&SkinHandleEvidence::resolvedBlockRetained, "resolved-block-retain-failed"},
        Row{&SkinHandleEvidence::resolvedTrackerRead, "resolved-tracker-unreadable"},
        Row{&SkinHandleEvidence::resolvedResourceRead, "resolved-resource-pointer-unreadable"},
        Row{&SkinHandleEvidence::resolvedResourcePresent, "resolved-resource-absent"}}) {
        auto e = ready(SkinTextureResourceKind::Resolved); e.*row.field = false;
        CHECK(std::string_view(skinHandleRejection(e)) == row.reason);
        e.resourceKind = SkinTextureResourceKind::Direct;
        CHECK(skinHandleRejection(e) == nullptr);
    }
}

TEST_CASE("Skin handle: empty and invalid variants cannot publish a typed handle") {
    for (auto kind : {SkinTextureResourceKind::Unchecked, SkinTextureResourceKind::Empty, SkinTextureResourceKind::Invalid}) {
        auto e = ready(kind);
        CHECK(std::string_view(skinHandleRejection(e))
            == (kind == SkinTextureResourceKind::Empty ? "variant-empty" : "variant-invalid"));
    }
    CHECK(std::string_view(skinTextureResourceKindName(SkinTextureResourceKind::Direct)) == "mce-texture");
    CHECK(std::string_view(skinTextureResourceKindName(SkinTextureResourceKind::Resolved)) == "dragon-resolved");
}

TEST_CASE("Skin handle: failed publication is reevaluated without retaining an earlier result") {
    for (auto kind : {SkinTextureResourceKind::Direct, SkinTextureResourceKind::Resolved}) {
        auto e = ready(kind); e.outerTrackerRaw = 0;
        CHECK(skinHandleRejection(e) != nullptr);
        e.outerTrackerRaw = 1;
        CHECK(skinHandleRejection(e) == nullptr);
        e.resourceKind = SkinTextureResourceKind::Empty;
        CHECK(skinHandleRejection(e) != nullptr);
        e.resourceKind = kind;
        CHECK(skinHandleRejection(e) == nullptr);
        ArmSkinEvidence arm{true, true, false, true, true, true, false,
            skinHandleRejection(e) == nullptr, false, 64, 64, SkinArmSize::Wide, "geometry.humanoid.customslim", false};
        CHECK(selectArmSkin(arm).native); CHECK(selectArmSkin(arm).slim);
        arm.dirty = true;
        CHECK_FALSE(selectArmSkin(arm).native);
    }
}

TEST_CASE("Skin handle: raw variant bytes are grouped by eight and never change the decision") {
    uint8_t bytes[16] = {0x00, 0x01, 0xab, 0xff, 0x10, 0x20, 0x30, 0x40, 0x7f, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09};
    CHECK(skinRawBytesHex(bytes, 16) == "0001abff10203040.7f80000000000009");
    CHECK(skinRawBytesHex(bytes, 0).empty());
    CHECK(skinRawBytesHex(bytes, 8) == "0001abff10203040");
    SkinHandleEvidence a = ready(), b = ready();
    b.rawRead = true; b.sdkVariantSize = 40; b.raw[0] = 0x7f;
    CHECK(skinHandleRejection(a) == skinHandleRejection(b));
    auto invalid = ready(SkinTextureResourceKind::Invalid);
    invalid.rawRead = true;
    CHECK(std::string_view(skinHandleRejection(invalid)) == "variant-invalid");
    CHECK(SkinHandleEvidence::rawBytes == 64);
}
