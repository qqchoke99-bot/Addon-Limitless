#include <doctest/doctest.h>

#include "gun/InteractKey.h"

namespace {
using namespace tacz::gun::interact;
} // namespace

TEST_CASE("InteractKey parses defaults, chords, Disabled, and formats HUD prompt") {
    auto def = loadInteractConfig(nlohmann::json::object());
    CHECK(def.enabled);
    CHECK(def.key.key == 'O');
    CHECK(def.key.modifiers == 0);
    CHECK(def.keyText() == "O");
    CHECK_FALSE(def.disableHudText);

    nlohmann::json custom = {
        {"interactKey", "Alt+F"},
        {"disableInteractHudText", true},
    };
    auto parsed = loadInteractConfig(custom);
    CHECK(parsed.enabled);
    CHECK(parsed.key.key == 'F');
    CHECK(parsed.key.modifiers == tacz::gun::unload::Alt);
    CHECK(parsed.keyText() == "Alt+F");
    CHECK(parsed.disableHudText);

    auto disabled = loadInteractConfig(nlohmann::json{{"interactKey", "Disabled"}});
    CHECK_FALSE(disabled.enabled);
    CHECK(disabled.keyText() == "Disabled");

    CHECK(formatInteractPrompt("[%s] 交互", "O") == "[O] 交互");
    CHECK(formatInteractPrompt("Press [%s] to Interact", "O") == "Press [O] to Interact");
    CHECK(formatInteractPrompt("[%1$s] Interact", "F") == "[F] Interact");
}

TEST_CASE("InteractKey block and entity whitelist/blacklist match Java defaults and overrides") {
    InteractConfig cfg;
    // Blocks in Java whitelist + Bedrock mapped variants
    CHECK(canInteractBlock("tacz:statue", cfg));
    CHECK(canInteractBlock("tacz:gun_smith_table", cfg));
    CHECK(canInteractBlock("tacz:workbench_a", cfg));
    CHECK(canInteractBlock("tacz:workbench_b", cfg));
    CHECK(canInteractBlock("tacz:workbench_c", cfg));
    CHECK(canInteractBlock("tacz:ammo_storage", cfg));
    CHECK(canInteractBlock("tacz:ammo_storage_gold", cfg));
    CHECK(canInteractBlock("tacz:ammo_storage_diamond", cfg));
    CHECK(canInteractBlock("tacz:gun_display_case", cfg));
    CHECK(canInteractBlock("minecraft:chest", cfg));
    CHECK(canInteractBlock("chest", cfg));
    CHECK(canInteractBlock("minecraft:oak_door", cfg));
    CHECK(canInteractBlock("minecraft:wooden_door", cfg));
    CHECK(canInteractBlock("minecraft:spruce_trapdoor", cfg));
    CHECK(canInteractBlock("minecraft:stone_button", cfg));
    CHECK(canInteractBlock("minecraft:oak_fence_gate", cfg));
    CHECK(canInteractBlock("minecraft:oak_hanging_sign", cfg));
    CHECK(canInteractBlock("minecraft:red_shulker_box", cfg));
    CHECK(canInteractBlock("minecraft:lever", cfg));
    CHECK(canInteractBlock("minecraft:frame", cfg));
    // Non-interactable blocks and iron door/trapdoor excluded
    CHECK_FALSE(canInteractBlock("minecraft:iron_door", cfg));
    CHECK_FALSE(canInteractBlock("minecraft:iron_trapdoor", cfg));
    CHECK_FALSE(canInteractBlock("minecraft:stone", cfg));
    CHECK_FALSE(canInteractBlock("tacz:target", cfg));

    // Entities in Java whitelist + Bedrock villager_v2
    CHECK(canInteractEntity("minecraft:villager", cfg));
    CHECK(canInteractEntity("minecraft:villager_v2", cfg));
    CHECK(canInteractEntity("minecraft:wandering_trader", cfg));
    CHECK(canInteractEntity("minecraft:horse", cfg));
    CHECK(canInteractEntity("minecraft:boat", cfg));
    CHECK(canInteractEntity("minecraft:minecart", cfg));
    CHECK_FALSE(canInteractEntity("minecraft:zombie", cfg));

    // Blacklist beats whitelist and built-in defaults
    cfg.whitelistBlocks.push_back("minecraft:diamond_block");
    cfg.blacklistBlocks.push_back("minecraft:chest");
    cfg.blacklistBlocks.push_back("minecraft:diamond_block");
    cfg.whitelistEntities.push_back("minecraft:iron_golem");
    cfg.blacklistEntities.push_back("minecraft:villager_v2");
    CHECK(canInteractBlock("tacz:statue", cfg));
    CHECK_FALSE(canInteractBlock("minecraft:chest", cfg));
    CHECK_FALSE(canInteractBlock("minecraft:diamond_block", cfg));
    CHECK(canInteractEntity("minecraft:iron_golem", cfg));
    CHECK_FALSE(canInteractEntity("minecraft:villager_v2", cfg));
}

TEST_CASE("InteractKey classifies normalized block targets by prompt kind") {
    CHECK(std::find(DefaultInteractBlockIds.begin(), DefaultInteractBlockIds.end(), "tacz:ammo_storage_gold")
          != DefaultInteractBlockIds.end());
    CHECK(std::find(DefaultInteractBlockIds.begin(), DefaultInteractBlockIds.end(), "tacz:ammo_storage_diamond")
          != DefaultInteractBlockIds.end());

    CHECK(classifyInteractBlock("") == InteractTargetKind::None);
    CHECK(classifyInteractBlock("tacz:gun_smith_table") == InteractTargetKind::Workbench);
    CHECK(classifyInteractBlock("tacz:workbench_a") == InteractTargetKind::Workbench);
    CHECK(classifyInteractBlock("tacz:workbench_b") == InteractTargetKind::Workbench);
    CHECK(classifyInteractBlock("tacz:workbench_c") == InteractTargetKind::Workbench);
    CHECK(classifyInteractBlock("tacz:ammo_storage") == InteractTargetKind::AmmoStorage);
    CHECK(classifyInteractBlock("tacz:ammo_storage_gold") == InteractTargetKind::AmmoStorage);
    CHECK(classifyInteractBlock("tacz:ammo_storage_diamond") == InteractTargetKind::AmmoStorage);
    CHECK(classifyInteractBlock("tacz:gun_display_case") == InteractTargetKind::DisplayCase);
    CHECK(classifyInteractBlock("tacz:gun_pegboard") == InteractTargetKind::Generic);
    CHECK(classifyInteractBlock("tacz:statue") == InteractTargetKind::Generic);
    CHECK(classifyInteractBlock("minecraft:chest") == InteractTargetKind::Generic);
}

TEST_CASE("InteractKey supports #tag callbacks and blacklist priority over whitelist and tags") {
    InteractConfig cfg;
    cfg.whitelistBlocks = {"#forge:custom_doors", "#minecraft:buttons", "minecraft:anvil"};
    cfg.blacklistBlocks = {"#forge:locked_doors", "minecraft:stone_button"};
    auto blockTag = [](std::string_view tag) {
        return tag == "forge:custom_doors" || tag == "minecraft:buttons" || tag == "wooden_buttons";
    };
    auto lockedTag = [](std::string_view tag) {
        return tag == "forge:custom_doors" || tag == "forge:locked_doors";
    };
    CHECK(canInteractBlock("mod:my_door", cfg, blockTag));
    CHECK_FALSE(canInteractBlock("mod:my_door", cfg, lockedTag));
    CHECK_FALSE(canInteractBlock("minecraft:stone_button", cfg, blockTag));
    CHECK(canInteractBlock("minecraft:anvil", cfg, [](std::string_view) { return false; }));

    cfg.whitelistEntities = {"#family:friendly", "#tacz:custom_mount"};
    cfg.blacklistEntities = {"#family:boss", "minecraft:horse"};
    auto mobTags = [](std::string_view tag) { return tag == "friendly"; };
    auto bossTags = [](std::string_view tag) { return tag == "friendly" || tag == "boss"; };
    CHECK(canInteractEntity("mod:helper", cfg, mobTags));
    CHECK_FALSE(canInteractEntity("mod:helper", cfg, bossTags));
    CHECK_FALSE(canInteractEntity("minecraft:horse", cfg, mobTags));
}
