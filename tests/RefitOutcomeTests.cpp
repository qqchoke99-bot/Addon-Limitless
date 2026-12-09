#include <doctest/doctest.h>
#include "gun/RefitOutcome.h"

using namespace tacz::gun;
using namespace tacz::gun::refit;

TEST_CASE("refit status of a decision rejection") {
    CHECK(statusOf(AttachmentRejection::None) == Status::Success);
    CHECK(statusOf(AttachmentRejection::NoFreeSlot) == Status::NoSpace);
    for (auto why : {AttachmentRejection::BadSlotIndex, AttachmentRejection::NotGun, AttachmentRejection::Locked,
                     AttachmentRejection::NotAttachment, AttachmentRejection::TypeNotAllowed,
                     AttachmentRejection::AttachmentNotAllowed, AttachmentRejection::EmptySlot,
                     AttachmentRejection::SameInventorySlot})
        CHECK(statusOf(why) == Status::Refused);
}

TEST_CASE("refit status of a transaction outcome") {
    CHECK(statusOf("", std::nullopt) == Status::Success);
    CHECK(statusOf("", AttachmentRejection::None) == Status::Success);
    CHECK(statusOf("Gun attachments are locked", AttachmentRejection::Locked) == Status::Refused);
    CHECK(statusOf("Inventory is full; cannot detach attachment", AttachmentRejection::NoFreeSlot) == Status::NoSpace);
    // Serialization and rollback failures carry an error text but no decision rejection.
    CHECK(statusOf("Cannot write attachment NBT", std::nullopt) == Status::Error);
    CHECK(statusOf("Attachment transaction failed; original items restored", AttachmentRejection::None) == Status::Error);
}
