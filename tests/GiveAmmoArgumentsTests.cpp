#include <doctest/doctest.h>
#include <ostream>

#include "pack/GiveAmmoArguments.h"

using namespace tacz::pack;

TEST_CASE("Give ammo accepts quoted and unquoted resource ids with an optional bounded count") {
    struct Row { std::string_view text; std::string_view id; int count; };
    Row const rows[] = {
        {"tacz:308", "tacz:308", 1},
        {"\"tacz:308\"", "tacz:308", 1},
        {"tacz:308 64", "tacz:308", 64},
        {"\"tacz:308\" 64", "tacz:308", 64},
        {"tacz:762x39 120", "tacz:762x39", 120},
        {"308", "minecraft:308", 1},
        {"308 64", "minecraft:308", 64},
        {"64", "minecraft:64", 1},
        {"other_pack:rifle/308 2304", "other_pack:rifle/308", 2304},
        {"other-pack.v2:ammo_308 1", "other-pack.v2:ammo_308", 1},
        {"  \t tacz:308 \r\n", "tacz:308", 1},
        {"\t\"tacz:308\"\t64\r\n", "tacz:308", 64},
        {"tacz:308 +64", "tacz:308", 64},
        {"tacz:308 00064", "tacz:308", 64},
        {"\u3000tacz:308\u300064\u3000", "tacz:308", 64},
        {"\u3000\"tacz:308\"\u30002304\u3000", "tacz:308", 2304},
        {"tacz:308\f\v64", "tacz:308", 64},
        {"missing:ammo", "missing:ammo", 1},
    };
    for (auto const& row : rows) {
        CAPTURE(row.text);
        auto args = parseGiveAmmoArguments(row.text);
        CHECK(args.error == GiveAmmoError::None);
        REQUIRE(args.id);
        CHECK(args.id->toString() == row.id);
        CHECK(args.count == row.count);
    }
}

TEST_CASE("Give ammo rejects malformed syntax without invoking game code") {
    struct Row { std::string_view text; GiveAmmoError error; };
    Row const rows[] = {
        {"", GiveAmmoError::MissingId},
        {" \t\r\n", GiveAmmoError::MissingId},
        {"\u3000", GiveAmmoError::MissingId},
        {"\"\"", GiveAmmoError::InvalidId},
        {":308", GiveAmmoError::InvalidId},
        {"tacz:", GiveAmmoError::InvalidId},
        {"tacz:ammo:308", GiveAmmoError::InvalidId},
        {"TACZ:308", GiveAmmoError::InvalidId},
        {"\"tacz:308 64\"", GiveAmmoError::InvalidId},
        {"\"tacz:308\u3000\"", GiveAmmoError::InvalidId},
        {"\"tacz:308", GiveAmmoError::InvalidQuotes},
        {"tacz:308\"", GiveAmmoError::InvalidQuotes},
        {"\"tacz:308\"64", GiveAmmoError::InvalidQuotes},
        {"\"tacz:308\"\" 64", GiveAmmoError::InvalidQuotes},
        {"tacz:308 0", GiveAmmoError::InvalidCount},
        {"tacz:308 -1", GiveAmmoError::InvalidCount},
        {"tacz:308 2305", GiveAmmoError::InvalidCount},
        {"tacz:308 2147483648", GiveAmmoError::InvalidCount},
        {"tacz:308 -2147483649", GiveAmmoError::InvalidCount},
        {"tacz:308 999999999999999999999999999999", GiveAmmoError::InvalidCount},
        {"tacz:308 1.5", GiveAmmoError::InvalidCount},
        {"tacz:308 1e2", GiveAmmoError::InvalidCount},
        {"tacz:308 abc", GiveAmmoError::InvalidCount},
        {"tacz:308 64x", GiveAmmoError::InvalidCount},
        {"tacz:308 \"64\"", GiveAmmoError::InvalidCount},
        {"tacz:308 +", GiveAmmoError::InvalidCount},
        {"tacz:308 ++64", GiveAmmoError::InvalidCount},
        {"tacz:308 \uff16\uff14", GiveAmmoError::InvalidCount},
        {"tacz:308 64 extra", GiveAmmoError::ExtraArguments},
        {"tacz:308 64 32", GiveAmmoError::ExtraArguments},
        {"tacz:308\u300064\u3000extra", GiveAmmoError::ExtraArguments},
    };
    for (auto const& row : rows) {
        CAPTURE(row.text);
        CHECK(parseGiveAmmoArguments(row.text).error == row.error);
    }
}

TEST_CASE("Give ammo count endpoints are inclusive for both quote forms") {
    for (auto prefix : {"tacz:308 ", "\"tacz:308\" "}) {
        for (int count : {1, 2, 64, 120, 2303, 2304}) {
            auto args = parseGiveAmmoArguments(std::string(prefix) + std::to_string(count));
            CHECK(args.error == GiveAmmoError::None);
            CHECK(args.count == count);
        }
    }
}
