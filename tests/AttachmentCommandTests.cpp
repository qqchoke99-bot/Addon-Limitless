#include <doctest/doctest.h>
#include "gun/AttachmentCommand.h"
using namespace tacz::gun;

TEST_CASE("Attachment command types accept case-insensitive constants and serialized names") {
    for (auto const& names:AttachmentTypes) {
        if (names.constant=="NONE") continue;
        CHECK(attachmentCommandType(names.constant)==names.constant);
        CHECK(attachmentCommandType(names.serialized)==names.constant);
    }
    CHECK(attachmentCommandType("eXtEnDeD_mAg")=="EXTENDED_MAG");
    for (auto text:{"NONE","none","","SCOPE "," scope","extended-mag","unknown","瞄具"})
        CHECK_FALSE(attachmentCommandType(text));
    for (int size:{0,1,9,36,40}) for (int slot:{-1,0,1,8,9,35,36,39,40,2147483647})
        CHECK(attachmentInventorySlot(slot,size)==(slot>=0 && slot<size));
}
TEST_CASE("Attachment two-slot commit keeps full values and rolls back a failed second write") {
    using J=nlohmann::json;
    J gun={{"GunId","fixture:gun"},{"Ammo",17},{"other",{1,2,3}}};
    J item={{"id","tacz:attachment"},{"tag",{{"AttachmentId","fixture:scope"},{"UnknownLong",1234567890123LL}}}};
    J installed=gun; installed["AttachmentSCOPE"]=item;
    J empty=nullptr;
    for (int failAt:{-1,0,1}) {
        std::vector<J> inventory{gun,item}; int writes=0;
        auto result=commitAttachmentSlots(0,gun,installed,1,item,empty,
            [&](int slot,J const& value) { if (writes++==failAt) throw 42; inventory[slot]=value; },
            [&](int slot,J const& value) { return inventory[slot]==value; });
        CHECK(result==(failAt<0 ? AttachmentCommit::Committed : AttachmentCommit::RolledBack));
        CHECK(inventory[0]==(failAt<0 ? installed : gun));
        CHECK(inventory[1]==(failAt<0 ? empty : item));
    }
}
TEST_CASE("Attachment commit detects silent write failure and reports rollback failure") {
    std::vector<int> slots{1,2};
    auto result=commitAttachmentSlots(0,1,10,1,2,20,
        [&](int slot,int value) { if (slot==0) slots[slot]=value; },
        [&](int slot,int value) { return slots[slot]==value; });
    CHECK(result==AttachmentCommit::RolledBack); CHECK(slots==std::vector<int>{1,2});
    result=commitAttachmentSlots(0,1,10,1,2,20,
        [&](int slot,int value) { if (value==1 || slot==1) throw 42; slots[slot]=value; },
        [&](int slot,int value) { return slots[slot]==value; });
    CHECK(result==AttachmentCommit::RollbackFailed);
}
TEST_CASE("Every attachment rejection has a concrete command error") {
    for (auto why:{AttachmentRejection::BadSlotIndex,AttachmentRejection::NotGun,AttachmentRejection::Locked,
        AttachmentRejection::NotAttachment,AttachmentRejection::TypeNotAllowed,AttachmentRejection::AttachmentNotAllowed,
        AttachmentRejection::NoFreeSlot,AttachmentRejection::EmptySlot,AttachmentRejection::SameInventorySlot})
        CHECK(std::string(attachmentRejectionText(why))!="Attachment operation failed");
}
