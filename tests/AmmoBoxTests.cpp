#include <doctest/doctest.h>

#include <limits>

#include "model/AmmoBox.h"

namespace {
namespace ab = tacz::model::ammobox;
} // namespace

TEST_CASE("AmmoBox constants and capacity scaling by tier and stackSize") {
    CHECK(ab::IronLevel == 0);
    CHECK(ab::GoldLevel == 1);
    CHECK(ab::DiamondLevel == 2);
    CHECK(ab::BaseStacksPerLevel == 3);
    CHECK(ab::DefaultColor == 0x727D6B);

    CHECK(ab::maxCapacity(64, ab::IronLevel) == 192);
    CHECK(ab::maxCapacity(64, ab::GoldLevel) == 384);
    CHECK(ab::maxCapacity(64, ab::DiamondLevel) == 576);

    CHECK(ab::maxCapacity(16, ab::IronLevel) == 48);
    CHECK(ab::maxCapacity(16, ab::GoldLevel) == 96);
    CHECK(ab::maxCapacity(16, ab::DiamondLevel) == 144);

    // Clamps stackSize >= 1 and level into [0, 2].
    CHECK(ab::maxCapacity(0, ab::IronLevel) == 3);
    CHECK(ab::maxCapacity(10, -5) == 30);
    CHECK(ab::maxCapacity(10, 99) == 90);
}

TEST_CASE("AmmoBox statueIndex matches Java AmmoBoxItem.getStatue across all 9 states") {
    ab::AmmoBoxState s;
    CHECK(ab::statueIndex(s) == 0); // Iron open (empty)

    s.ammoId    = "tacz:9mm";
    s.ammoCount = 0;
    CHECK(ab::statueIndex(s) == 0); // Iron open (count == 0)

    s.ammoCount = 1;
    CHECK(ab::statueIndex(s) == 1); // Iron closed

    s.level     = ab::GoldLevel;
    s.ammoCount = 0;
    CHECK(ab::statueIndex(s) == 2); // Gold open
    s.ammoCount = 10;
    CHECK(ab::statueIndex(s) == 3); // Gold closed

    s.level     = ab::DiamondLevel;
    s.ammoId    = "tacz:empty";
    s.ammoCount = 50;
    CHECK(ab::statueIndex(s) == 4); // Diamond open ("tacz:empty" treated as empty)
    s.ammoId    = "tacz:556x45";
    CHECK(ab::statueIndex(s) == 5); // Diamond closed

    // Creative box: 6 when empty, 7 when bound to an ammo ID (regardless of ammoCount).
    s.creative  = true;
    s.ammoId.clear();
    s.ammoCount = 0;
    CHECK(ab::statueIndex(s) == 6);
    s.ammoId = "tacz:9mm";
    CHECK(ab::statueIndex(s) == 7);

    // AllTypeCreative box: always 8.
    s.allTypeCreative = true;
    CHECK(ab::statueIndex(s) == 8);
    s.ammoId.clear();
    s.creative = false;
    CHECK(ab::statueIndex(s) == 8);
}

TEST_CASE("AmmoBox fillFraction and effectiveColor") {
    ab::AmmoBoxState s;
    CHECK(ab::effectiveColor(s) == ab::DefaultColor);
    s.color = 0x123456;
    CHECK(ab::effectiveColor(s) == 0x123456);
    s.color = static_cast<int32_t>(0xFFABCDEF);
    CHECK(ab::effectiveColor(s) == 0xABCDEF);

    s.level     = ab::IronLevel;
    s.ammoId    = "";
    s.ammoCount = 0;
    CHECK(ab::fillFraction(s, 64) == doctest::Approx(0.0f));

    s.ammoId    = "tacz:9mm";
    s.ammoCount = 96; // half of 192
    CHECK(ab::fillFraction(s, 64) == doctest::Approx(0.5f));

    s.ammoCount = 999; // clamped to 1.0
    CHECK(ab::fillFraction(s, 64) == doctest::Approx(1.0f));

    s.creative  = true;
    s.ammoCount = 0;
    CHECK(ab::fillFraction(s, 64) == doctest::Approx(1.0f));

    s.creative        = false;
    s.allTypeCreative = true;
    s.ammoId.clear();
    CHECK(ab::fillFraction(s, 64) == doctest::Approx(1.0f));
}

TEST_CASE("AmmoBox inventory right-click deposit and extract rules match Java overrideStackedOnOther") {
    ab::AmmoBoxState box;
    box.level = ab::IronLevel; // maxCapacity(64, 0) = 192

    // Empty box cannot extract to empty slot.
    CHECK_FALSE(ab::canExtractToEmptySlot(box));
    CHECK_FALSE(ab::applyRightClickEmptySlot(box, 64).applied);

    // Deposit 50 rounds into empty box binds AmmoId.
    auto dep1 = ab::applyRightClickAmmoSlot(box, "tacz:9mm", 50, 64);
    CHECK(dep1.applied);
    CHECK(dep1.consumedFromSlot == 50);
    CHECK(box.ammoId == "tacz:9mm");
    CHECK(box.ammoCount == 50);

    // Mismatched ammo type is rejected.
    CHECK_FALSE(ab::canDepositAmmoType(box, "tacz:556x45"));
    CHECK_FALSE(ab::applyRightClickAmmoSlot(box, "tacz:556x45", 10, 64).applied);

    // Fill up to cap (192).
    box.ammoCount = 170;
    auto dep2     = ab::applyRightClickAmmoSlot(box, "tacz:9mm", 64, 64);
    CHECK(dep2.applied);
    CHECK(dep2.consumedFromSlot == 22);
    CHECK(box.ammoCount == 192);

    // Full box rejects further deposit.
    CHECK_FALSE(ab::applyRightClickAmmoSlot(box, "tacz:9mm", 10, 64).applied);

    // Extract to empty slot takes up to 1 stack (64), leaving 128.
    auto ext1 = ab::applyRightClickEmptySlot(box, 64);
    CHECK(ext1.applied);
    CHECK(ext1.extractedToSlot == 64);
    CHECK(box.ammoCount == 128);
    CHECK(box.ammoId == "tacz:9mm");

    // Extract remainder clears AmmoId when hitting 0.
    box.ammoCount = 30;
    auto ext2     = ab::applyRightClickEmptySlot(box, 64);
    CHECK(ext2.applied);
    CHECK(ext2.extractedToSlot == 30);
    CHECK(box.ammoCount == 0);
    CHECK(box.ammoId.empty());

    // Creative box binds type without consuming slot and cannot extract.
    ab::AmmoBoxState creativeBox;
    creativeBox.creative = true;
    auto cDep            = ab::applyRightClickAmmoSlot(creativeBox, "tacz:12g", 10, 32);
    CHECK(cDep.applied);
    CHECK(cDep.consumedFromSlot == 0);
    CHECK(creativeBox.ammoId == "tacz:12g");
    CHECK(creativeBox.ammoCount == std::numeric_limits<int32_t>::max());
    CHECK_FALSE(ab::canExtractToEmptySlot(creativeBox));
    CHECK_FALSE(ab::applyRightClickEmptySlot(creativeBox, 32).applied);

    // AllTypeCreative box neither deposits nor extracts.
    ab::AmmoBoxState allBox;
    allBox.allTypeCreative = true;
    CHECK_FALSE(ab::canDepositAmmoType(allBox, "tacz:9mm"));
    CHECK_FALSE(ab::canExtractToEmptySlot(allBox));
}
