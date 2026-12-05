#include "block/WorkbenchBlock.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <exception>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>

#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"

#include "mc/common/Brightness.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/core/resource/PackIdVersion.h"
#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/core/utility/LinkedAssetValidator.h"
#include "mc/deps/core/utility/NonOwnerPointer.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/shared_types/v1_26_20/block/VanillaBlockData.h"
#include "mc/entity/components/MoveInputComponent.h"
#include "mc/entity/components/ServerPlayerCurrentMovementComponent.h"
#include "mc/input/MoveInputState.h"
#include "mc/network/packet/PlayerAuthInputPacketPayload.h"
#include "mc/platform/UUID.h"
#include "mc/resources/PackInstance.h"
#include "mc/resources/PackLoadContext.h"
#include "mc/resources/PackReport.h"
#include "mc/resources/ResourcePackManager.h"
#include "mc/safety/RedactableString.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/gamemode/GameMode.h"
#include "mc/world/gamemode/InteractionResult.h"
#include "mc/world/gamemode/SurvivalMode.h"
#include "mc/world/item/HandSlot.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemInstance.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/ItemTag.h"
#include "mc/world/item/registry/ItemRegistryManager.h"
#include "mc/world/item/registry/ItemRegistryRef.h"
#include "mc/world/inventory/simulation/validation/DynamicContainerValidation.h"
#include "mc/world/inventory/simulation/validation/ShulkerBoxContainerValidation.h"
#include "mc/world/level/BlockPalette.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/ILevel.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/BlockOcclusionType.h"
#include "mc/world/level/block/BlockProperty.h"
#include "mc/world/level/block/BlockShape.h"
#include "mc/world/level/block/BlockType.h"
#include "mc/world/level/block/actor/BlockActor.h"
#include "mc/world/level/block/actor/BlockActorRendererId.h"
#include "mc/world/level/block/actor/BlockActorType.h"
#include "mc/world/level/block/actor/DecoratedPotBlockActor.h"
#include "mc/world/level/block/actor/ShulkerBoxBlockActor.h"
#include "mc/world/level/block/actor/VanillaBlockActor.h"
#include "mc/world/level/block/actor/VanillaBlockActorFactory.h"
#include "mc/world/level/block/definition/BlockDefinition.h"
#include "mc/world/level/block/definition/BlockDefinitionGroup.h"
#include "mc/world/level/block/definition/BlockDescription.h"
#include "mc/world/level/block/definition/ServerBlockProperty.h"
#include "mc/world/level/block/registry/BlockTypeRegistry.h"
#include "mc/world/level/material/Material.h"
#include "mc/world/phys/AABB.h"
#include "mc/world/phys/HitResult.h"
#include "mc/world/phys/HitResultType.h"
#include "config/RuntimeConfig.h"
#include "mc/world/redstone/circuit/CircuitSceneGraph.h"
#include "mc/world/redstone/circuit/CircuitSystem.h"
#include "mc/world/redstone/circuit/components/BaseCircuitComponent.h"
#include "mc/world/redstone/circuit/components/CircuitComponentType.h"
#include "mc/world/redstone/circuit/components/ComparatorCapacitor.h"
#ifdef TACZ_CLIENT
#include "mc/client/renderer/block/BlockGraphics.h"
#include "mc/client/renderer/block/TextureItem.h"
#include "mc/client/world/level/block/ClientBlockData.h"
#include "mc/deps/json/Value.h"
#include "mc/entity/components/RawMoveInputComponent.h"

#include "client/ui/ModalScene.h"
#else
class BlockGraphics;
#endif

#include "block/TaczCraftingRecipes.h"
#include "gun/WorkbenchCraft.h"
#include "mod/TaczMod.h"
#include "model/AmmoStorage.h"
#include "model/TaczBlocks.h"
#include "nbt/AmmoItem.h"
#include "nbt/GunItem.h"
#include "nbt/PackItem.h"
#include "net/AmmoStoragePackets.h"

namespace tacz::block::workbench {
namespace {

struct WorkbenchBlockSpec {
    std::string_view id;
    std::string_view resourcePath;
    bool             hasPart = true;
};

constexpr std::array<WorkbenchBlockSpec, 4> WorkbenchBlocks = {{
    {"tacz:gun_smith_table", "blocks/gun_smith_table.json", true},
    {"tacz:workbench_a", "blocks/workbench_a.json", false},
    {"tacz:workbench_b", "blocks/workbench_b.json", true},
    {"tacz:workbench_c", "blocks/workbench_c.json", true},
}};

bool isRegisteredCustomBlockName(std::string_view name) {
    return gun::workbench::isWorkbenchBlockName(name) || model::blocks::isAnyTaczBlockName(name);
}

std::string_view oppositeCardinal(std::string_view dir) {
    if (dir == "north") return "south";
    if (dir == "south") return "north";
    if (dir == "west")  return "east";
    return "west";
}

std::string_view clockwiseCardinal(std::string_view dir) {
    if (dir == "north") return "east";
    if (dir == "east")  return "south";
    if (dir == "south") return "west";
    return "north";
}

std::string_view counterClockwiseCardinal(std::string_view dir) {
    if (dir == "north") return "west";
    if (dir == "west")  return "south";
    if (dir == "south") return "east";
    return "north";
}

std::string targetBlockDefinitionJson(bool withRedstoneProducer, bool multiBoxCollision) {
    nlohmann::json perms = nlohmann::json::array();
    auto           addCardinals = [&](std::string const& condPrefix,
                            nlohmann::json const& nsCol,
                            nlohmann::json const& nsSel,
                            nlohmann::json const& ewCol,
                            nlohmann::json const& ewSel) {
        perms.push_back({
            {"condition",
             condPrefix
                 + " && (q.block_state('minecraft:cardinal_direction') == 'north' || "
                   "q.block_state('minecraft:cardinal_direction') == 'south')"},
            {"components", {{"minecraft:collision_box", nsCol}, {"minecraft:selection_box", nsSel}}},
        });
        perms.push_back({
            {"condition",
             condPrefix
                 + " && (q.block_state('minecraft:cardinal_direction') == 'east' || "
                   "q.block_state('minecraft:cardinal_direction') == 'west')"},
            {"components", {{"minecraft:collision_box", ewCol}, {"minecraft:selection_box", ewSel}}},
        });
    };

    perms.push_back({
        {"condition", "q.block_state('tacz:part') == 0 && !q.block_state('tacz:stand')"},
        {"components",
         {
             {"minecraft:collision_box", {{"origin", {-2, 0, -2}}, {"size", {4, 4, 4}}}},
             {"minecraft:selection_box", {{"origin", {-2, 0, -2}}, {"size", {4, 4, 4}}}},
         }},
    });
    // Bottom stand in Java TargetBlock.java:45-46 is T-shaped: post (4x16x4) + crossbar (12x3x4 at y=13..16).
    // Note: Bedrock BlockSelectionBoxComponent stores only a single AABB, so selection_box uses the tight
    // enclosing slab, while collision_box uses both boxes when format_version >= 1.21.130 is accepted.
    nlohmann::json const nsLowerCol =
        multiBoxCollision
            ? nlohmann::json::array({
                  {{"origin", {-2, 0, -2}}, {"size", {4, 16, 4}}},
                  {{"origin", {-6, 13, -2}}, {"size", {12, 3, 4}}},
              })
            : nlohmann::json::object({{"origin", {-6, 0, -2}}, {"size", {12, 16, 4}}});
    nlohmann::json const ewLowerCol =
        multiBoxCollision
            ? nlohmann::json::array({
                  {{"origin", {-2, 0, -2}}, {"size", {4, 16, 4}}},
                  {{"origin", {-2, 13, -6}}, {"size", {4, 3, 12}}},
              })
            : nlohmann::json::object({{"origin", {-2, 0, -6}}, {"size", {4, 16, 12}}});
    nlohmann::json const nsBox = {{"origin", {-6, 0, -2}}, {"size", {12, 16, 4}}};
    nlohmann::json const ewBox = {{"origin", {-2, 0, -6}}, {"size", {4, 16, 12}}};

    addCardinals("q.block_state('tacz:part') == 0 && q.block_state('tacz:stand')", nsLowerCol, nsBox, ewLowerCol, ewBox);
    addCardinals("q.block_state('tacz:part') == 1 && q.block_state('tacz:stand')", nsBox, nsBox, ewBox, ewBox);
    perms.push_back({
        {"condition", "q.block_state('tacz:part') == 1 && !q.block_state('tacz:stand')"},
        {"components",
         {
             {"minecraft:collision_box", false},
             {"minecraft:selection_box", false},
         }},
    });
    if (withRedstoneProducer) {
        for (int power = 1; power <= 15; ++power) {
            perms.push_back({
                {"condition", "q.block_state('tacz:power') == " + std::to_string(power)},
                {"components",
                 {
                     {"minecraft:redstone_producer",
                      {
                          {"power", power},
                          {"connected_faces", {"north", "south", "east", "west", "up", "down"}},
                      }},
                 }},
            });
        }
    }
    nlohmann::json powers = nlohmann::json::array();
    for (int p = 0; p <= 15; ++p) powers.push_back(p);
    std::string_view const fmtVer =
        multiBoxCollision ? "1.26.20" : (withRedstoneProducer ? "1.21.120" : "1.21.80");
    nlohmann::json components = {
        {"minecraft:collision_box", {{"origin", {-6, 0, -2}}, {"size", {12, 16, 4}}}},
        {"minecraft:selection_box", {{"origin", {-6, 0, -2}}, {"size", {12, 16, 4}}}},
        {"minecraft:destructible_by_mining", {{"seconds_to_destroy", 2.0}}},
        {"minecraft:destructible_by_explosion", {{"explosion_resistance", 3.0}}},
        {"minecraft:light_dampening", 0},
        {"minecraft:map_color", "#A87C4F"},
    };
    if (multiBoxCollision || withRedstoneProducer) {
        components["minecraft:movable"] = {{"movement_type", "popped"}};
    }
    if (multiBoxCollision) {
        components["minecraft:connection_rule"] = {{"accepts_connections_from", "none"}};
    }
    nlohmann::json root = {
        {"format_version", fmtVer},
        {"minecraft:block",
         {
             {"description",
              {
                  {"identifier", "tacz:target"},
                  {"menu_category", {{"category", "none"}}},
                  {"traits",
                   {{"minecraft:placement_direction",
                     {{"enabled_states", {"minecraft:cardinal_direction"}}, {"y_rotation_offset", 180.0}}}}},
                  {"states",
                   {
                       {"tacz:part", {0, 1}},
                       {"tacz:stand", {true, false}},
                       {"tacz:power", std::move(powers)},
                   }},
              }},
             {"components", std::move(components)},
             {"permutations", std::move(perms)},
         }},
    };
    return root.dump(2);
}

std::string statueBlockDefinitionJson(bool withMovable) {
    return std::string(R"json({
  "format_version": ")json")
         + (withMovable ? "1.21.120" : "1.21.80") + R"json(",
  "minecraft:block": {
    "description": {
      "identifier": "tacz:statue",
      "menu_category": {
        "category": "none"
      },
      "traits": {
        "minecraft:placement_direction": {
          "enabled_states": [
            "minecraft:cardinal_direction"
          ],
          "y_rotation_offset": 180.0
        }
      },
      "states": {
        "tacz:part": [0, 1]
      }
    },
    "components": {
      "minecraft:collision_box": {
        "origin": [-8, 0, -8],
        "size": [16, 16, 16]
      },
      "minecraft:selection_box": {
        "origin": [-8, 0, -8],
        "size": [16, 16, 16]
      },
      "minecraft:destructible_by_mining": {
        "seconds_to_destroy": 2.0
      },
      "minecraft:destructible_by_explosion": {
        "explosion_resistance": 3.0
      },
      "minecraft:light_dampening": 0,
      "minecraft:map_color": "#D8D4CC")json"
         + (withMovable ? R"json(,
      "minecraft:movable": {
        "movement_type": "popped"
      })json"
                        : "")
         + R"json(
    }
  }
})json";
}

// Pure-C++ block definitions without geometry or material_instances; client renders via BlockActorRendererOnly.
std::string workbenchBlockDefinitionJson(WorkbenchBlockSpec const& spec, bool withMovable) {
    std::string const statesJson = spec.hasPart ? R"json(,
      "states": {
        "tacz:part": [0, 1]
      })json"
                                                : "";
    return std::string(R"json({
  "format_version": ")json")
         + (withMovable ? "1.21.120" : "1.21.80") + R"json(",
  "minecraft:block": {
    "description": {
      "identifier": ")json"
         + std::string(spec.id) + R"json(",
      "menu_category": {
        "category": "none"
      },
      "traits": {
        "minecraft:placement_direction": {
          "enabled_states": [
            "minecraft:cardinal_direction"
          ],
          "y_rotation_offset": 180.0
        }
      })json"
         + statesJson + R"json(
    },
    "components": {
      "minecraft:collision_box": {
        "origin": [-8, 0, -8],
        "size": [16, 16, 16]
      },
      "minecraft:selection_box": {
        "origin": [-8, 0, -8],
        "size": [16, 16, 16]
      },
      "minecraft:destructible_by_mining": {
        "seconds_to_destroy": 2.0
      },
      "minecraft:destructible_by_explosion": {
        "explosion_resistance": 3.0
      },
      "minecraft:light_dampening": 0,
      "minecraft:map_color": "#6B5344")json"
         + (withMovable ? R"json(,
      "minecraft:movable": {
        "movement_type": "popped"
      })json"
                        : "")
         + R"json(
    }
  }
})json";
}

nlohmann::json box3ToJson(model::blocks::Box3 const& b) {
    auto const box = model::blocks::box3ToBedrockBox(b);
    return {
        {"origin", box.origin},
        {"size", box.size},
    };
}

nlohmann::json boxesToJson(std::vector<model::blocks::Box3> const& boxes) {
    if (boxes.size() == 1) return box3ToJson(boxes[0]);
    nlohmann::json arr = nlohmann::json::array();
    for (auto const& b : boxes) arr.push_back(box3ToJson(b));
    return arr;
}

nlohmann::json selectionBox3ToJson(model::blocks::Box3 const& b) {
    auto const box = model::blocks::box3ToBedrockSelectionBox(b);
    return {
        {"origin", box.origin},
        {"size", box.size},
    };
}

nlohmann::json selectionBoxesToJson(std::vector<model::blocks::Box3> const& boxes) {
    if (boxes.size() == 1) return selectionBox3ToJson(boxes[0]);
    nlohmann::json arr = nlohmann::json::array();
    for (auto const& b : boxes) arr.push_back(selectionBox3ToJson(b));
    return arr;
}

std::string pegboardBlockDefinitionJson(std::string_view id, int lightEmission, bool multiBoxCollision, bool withMovable) {
    using namespace model::blocks;
    nlohmann::json perms = nlohmann::json::array();
    constexpr std::array<std::string_view, 4> kCardinals{"north", "south", "west", "east"};
    constexpr std::array<PegboardShape, 3> kShapes{
        PegboardShape::Straight,
        PegboardShape::CornerLeft,
        PegboardShape::CornerRight,
    };
    nlohmann::json const fullBox = {{"origin", {-8, 0, -8}}, {"size", {16, 16, 16}}};
    for (auto dir : kCardinals) {
        for (auto shape : kShapes) {
            auto const     shapeStr = pegboardShapeToString(shape);
            auto const     boxes    = pegboardShapeBoxes(dir, shape);
            nlohmann::json col      = (shape == PegboardShape::Straight)
                                        ? box3ToJson(boxes[0])
                                        : (multiBoxCollision ? boxesToJson(boxes) : fullBox);
            nlohmann::json sel      = (shape == PegboardShape::Straight) ? selectionBox3ToJson(boxes[0]) : fullBox;
            nlohmann::json permComps = {
                {"minecraft:collision_box", std::move(col)},
                {"minecraft:selection_box", std::move(sel)},
            };
            if (multiBoxCollision) {
                nlohmann::json dirs = nlohmann::json::array({std::string(oppositeCardinal(dir))});
                if (shape == PegboardShape::CornerLeft) {
                    dirs.push_back(std::string(clockwiseCardinal(dir)));
                } else if (shape == PegboardShape::CornerRight) {
                    dirs.push_back(std::string(counterClockwiseCardinal(dir)));
                }
                permComps["minecraft:connection_rule"] = {
                    {"accepts_connections_from", "all"},
                    {"enabled_directions", std::move(dirs)},
                };
            }
            perms.push_back({
                {"condition",
                 "q.block_state('minecraft:cardinal_direction') == '" + std::string(dir)
                     + "' && q.block_state('tacz:shape') == '" + std::string(shapeStr) + "'"},
                {"components", std::move(permComps)},
            });
        }
    }
    nlohmann::json components = {
        {"minecraft:collision_box", {{"origin", {-8, 0, 5}}, {"size", {16, 16, 3}}}},
        {"minecraft:selection_box", {{"origin", {-8, 0, 5}}, {"size", {16, 16, 3}}}},
        {"minecraft:destructible_by_mining", {{"seconds_to_destroy", 5.0}}},
        {"minecraft:destructible_by_explosion", {{"explosion_resistance", 6.0}}},
        {"minecraft:light_dampening", 0},
        {"minecraft:light_emission", lightEmission},
        {"minecraft:map_color", "#808080"},
    };
    if (multiBoxCollision || withMovable) {
        components["minecraft:movable"] = {{"movement_type", "popped"}};
    }
    if (multiBoxCollision) {
        components["minecraft:connection_rule"] = {
            {"accepts_connections_from", "all"},
            {"enabled_directions", {"south"}},
        };
    }
    nlohmann::json root = {
        {"format_version", multiBoxCollision ? "1.26.20" : (withMovable ? "1.21.120" : "1.21.80")},
        {"minecraft:block",
         {
             {"description",
              {
                  {"identifier", std::string(id)},
                  {"menu_category", {{"category", "none"}}},
                  {"traits",
                   {{"minecraft:placement_direction",
                     {{"enabled_states", {"minecraft:cardinal_direction"}}, {"y_rotation_offset", 180.0}}}}},
                  {"states",
                   {
                       {"tacz:dyed", {false, true}},
                       {"tacz:shape", {"straight", "corner_left", "corner_right"}},
                   }},
              }},
             {"components", std::move(components)},
             {"permutations", std::move(perms)},
         }},
    };
    return root.dump(2);
}

std::string displayCaseBlockDefinitionJson(bool multiBoxCollision, bool withMovable) {
    using namespace model::blocks;
    nlohmann::json perms = nlohmann::json::array();
    constexpr std::array<std::string_view, 4> kCardinals{"north", "south", "west", "east"};
    for (auto dir : kCardinals) {
        auto const lockedCol = boxesToJson(displayCaseShapeBoxes(dir, true, false));
        auto const lockedSel = selectionBoxesToJson(displayCaseShapeBoxes(dir, true, false));
        nlohmann::json lockedComps = {
            {"minecraft:collision_box", lockedCol},
            {"minecraft:selection_box", lockedSel},
        };
        if (multiBoxCollision) {
            lockedComps["minecraft:connection_rule"] = {
                {"accepts_connections_from", "all"},
                {"enabled_directions", {std::string(oppositeCardinal(dir))}},
            };
        }
        perms.push_back({
            {"condition",
             "q.block_state('minecraft:cardinal_direction') == '" + std::string(dir)
                 + "' && q.block_state('tacz:locked')"},
            {"components", std::move(lockedComps)},
        });

        nlohmann::json const openCol =
            multiBoxCollision ? boxesToJson(displayCaseShapeBoxes(dir, false, false)) : lockedCol;
        nlohmann::json const openSel = selectionBoxesToJson(displayCaseShapeBoxes(dir, false, true));
        nlohmann::json       openComps = {
            {"minecraft:collision_box", openCol},
            {"minecraft:selection_box", openSel},
        };
        if (multiBoxCollision) {
            openComps["minecraft:connection_rule"] = {
                {"accepts_connections_from", "all"},
                {"enabled_directions", {std::string(oppositeCardinal(dir))}},
            };
        }
        perms.push_back({
            {"condition",
             "q.block_state('minecraft:cardinal_direction') == '" + std::string(dir)
                 + "' && !q.block_state('tacz:locked')"},
            {"components", std::move(openComps)},
        });
    }
    nlohmann::json components = {
        {"minecraft:collision_box", {{"origin", {-8, 0, -4}}, {"size", {16, 16, 12}}}},
        {"minecraft:selection_box", {{"origin", {-8, 0, -4}}, {"size", {16, 16, 12}}}},
        {"minecraft:destructible_by_mining", {{"seconds_to_destroy", 0.5}}},
        {"minecraft:destructible_by_explosion", {{"explosion_resistance", 1200.0}}},
        {"minecraft:light_dampening", 0},
        {"minecraft:map_color", "#606870"},
    };
    if (multiBoxCollision || withMovable) {
        components["minecraft:movable"] = {{"movement_type", "popped"}};
    }
    if (multiBoxCollision) {
        components["minecraft:connection_rule"] = {
            {"accepts_connections_from", "all"},
            {"enabled_directions", {"south"}},
        };
    }
    nlohmann::json root = {
        {"format_version", multiBoxCollision ? "1.26.20" : (withMovable ? "1.21.120" : "1.21.80")},
        {"minecraft:block",
         {
             {"description",
              {
                  {"identifier", std::string(GunDisplayCaseBlockName)},
                  {"menu_category", {{"category", "none"}}},
                  {"traits",
                   {{"minecraft:placement_direction",
                     {{"enabled_states", {"minecraft:cardinal_direction"}}, {"y_rotation_offset", 180.0}}}}},
                  {"states",
                   {
                       {"tacz:locked", {true, false}},
                       {"tacz:left", {false, true}},
                       {"tacz:right", {false, true}},
                       {"tacz:up", {false, true}},
                       {"tacz:down", {false, true}},
                   }},
              }},
             {"components", std::move(components)},
             {"permutations", std::move(perms)},
         }},
    };
    return root.dump(2);
}

std::string ammoStorageBlockDefinitionJson(std::string_view id, std::string_view mapColor, bool withMovable) {
    nlohmann::json components = {
        {"minecraft:collision_box", {{"origin", {-8, 0, -8}}, {"size", {16, 16, 16}}}},
        {"minecraft:selection_box", {{"origin", {-8, 0, -8}}, {"size", {16, 16, 16}}}},
        {"minecraft:destructible_by_mining", {{"seconds_to_destroy", 2.0}}},
        {"minecraft:destructible_by_explosion", {{"explosion_resistance", 2.0}}},
        {"minecraft:light_dampening", 15},
        {"minecraft:map_color", std::string(mapColor)},
    };
    if (withMovable) {
        components["minecraft:movable"] = {{"movement_type", "popped"}};
    }
    nlohmann::json root = {
        {"format_version", withMovable ? "1.21.120" : "1.21.80"},
        {"minecraft:block",
         {
             {"description",
              {
                  {"identifier", std::string(id)},
                  {"menu_category", {{"category", "none"}}},
                  {"traits",
                   {{"minecraft:placement_direction",
                     {{"enabled_states", {"minecraft:cardinal_direction"}}, {"y_rotation_offset", 180.0}}}}},
              }},
             {"components", std::move(components)},
         }},
    };
    return root.dump(2);
}

static_assert(std::is_same_v<
              decltype(&BlockDefinitionGroup::loadResources),
              void (BlockDefinitionGroup::*)(
                  ResourcePackManager const&,
                  Experiments const&,
                  Bedrock::NonOwnerPointer<LinkedAssetValidator>
              )>);
static_assert(std::is_same_v<
              decltype(&BlockDefinitionGroup::digestServerBlockProperties),
              void (BlockDefinitionGroup::*)(std::vector<ServerBlockProperty> const&)>);
static_assert(std::is_same_v<decltype(&BlockPalette::cacheBlockComponentData), void (BlockPalette::*)()>);
static_assert(std::is_same_v<
              decltype(&VanillaBlockActorFactory::createBlockActor),
              std::shared_ptr<BlockActor> (*)(BlockPos const&, BlockType const&)>);
using LoadStaticFn = std::shared_ptr<BlockActor> (*)(
    BlockType const&,
    BlockPos const&,
    ILevel&,
    CompoundTag const&,
    DataLoadHelper&
);
static_assert(std::is_same_v<decltype(static_cast<LoadStaticFn>(&BlockActor::loadStatic)), LoadStaticFn>);
static_assert(std::is_same_v<
              decltype(&VanillaBlockActor::$load),
              void (VanillaBlockActor::*)(ILevel&, CompoundTag const&, DataLoadHelper&)>);
static_assert(std::is_same_v<decltype(&VanillaBlockActor::$setAABB), void (VanillaBlockActor::*)(AABB const&)>);
static_assert(std::is_same_v<
              decltype(&Block::use),
              bool (Block::*)(Player&, BlockPos const&, uchar, HandSlot, std::optional<Vec3>) const>);
static_assert(std::is_same_v<
              decltype(&Block::asItemInstance),
              ItemInstance (Block::*)(BlockSource&, BlockPos const&, bool) const>);
static_assert(std::is_same_v<
              decltype(&BlockType::$getPlacementBlock),
              Block const& (BlockType::*)(Actor const&, BlockPos const&, uchar, Vec3 const&, int) const>);
using BlockClipWithShapeFn = HitResult (Block::*)(
    BlockSource const&,
    BlockPos const&,
    Vec3 const&,
    Vec3 const&,
    ShapeType,
    optional_ref<GetCollisionShapeInterface const>
) const;
static_assert(std::is_same_v<decltype(static_cast<BlockClipWithShapeFn>(&Block::clip)), BlockClipWithShapeFn>);
static_assert(std::is_same_v<
              decltype(&GameMode::$startDestroyBlock),
              bool (GameMode::*)(BlockPos const&, uchar, bool&)>);
static_assert(std::is_same_v<
              decltype(&SurvivalMode::$startDestroyBlock),
              bool (SurvivalMode::*)(BlockPos const&, uchar, bool&)>);
static_assert(std::is_same_v<decltype(&CircuitSystem::evaluate), void (CircuitSystem::*)(BlockSource*)>);
static_assert(std::is_same_v<
              decltype(&GameMode::baseUseItem),
              bool (GameMode::*)(ItemStack const&, HandSlot)>);
#ifdef TACZ_CLIENT
static_assert(std::is_same_v<
              decltype(&GameMode::$useItem),
              bool (GameMode::*)(ItemStack&, HandSlot)>);
static_assert(std::is_same_v<
              decltype(&SurvivalMode::$useItem),
              bool (SurvivalMode::*)(ItemStack&, HandSlot const)>);
static_assert(std::is_same_v<
              decltype(&GameMode::$useItemOn),
              InteractionResult (GameMode::*)(
                  ItemStack&,
                  BlockPos const&,
                  uchar,
                  Vec3 const&,
                  HandSlot,
                  Block const*,
                  bool
              )>);
static_assert(std::is_same_v<
              decltype(&BlockGraphics::initBlocks),
              void (*)(ResourcePackManager&, Experiments const&)>);
static_assert(std::is_same_v<
              decltype(&BlockGraphics::registerBlockGraphics),
              BlockGraphics& (*)(BlockGraphics::BlockDataValuesMap&, HashedString const&, BlockShape)>);
static_assert(std::is_same_v<
              decltype(&BlockGraphics::setTextureItem),
              BlockGraphics& (BlockGraphics::*)(
                  std::string const&,
                  std::string const&,
                  std::string const&,
                  std::string const&,
                  std::string const&,
                  std::string const&
              )>);
#endif

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

#ifdef TACZ_CLIENT
std::array<BlockGraphics*, WorkbenchBlocks.size()> workbenchBlockGraphics{};
BlockGraphics*                                     targetBlockGraphics       = nullptr;
BlockGraphics*                                     statueBlockGraphics       = nullptr;
BlockGraphics*                                     gunPegboardBlockGraphics  = nullptr;
BlockGraphics*                                     glowPegboardBlockGraphics = nullptr;
BlockGraphics*                                     displayCaseBlockGraphics  = nullptr;
std::array<BlockGraphics*, 3>                      ammoStorageBlockGraphics{};
#endif

std::mutex                                          drivenComparatorsMutex;
std::set<std::tuple<void const*, int, int, int>>    drivenComparators;

bool loadResourcesHooked           = false;
bool digestServerBlocksHooked      = false;
bool cacheBlockDataHooked          = false;
bool createBlockActorHooked        = false;
bool loadStaticBlockActorHooked    = false;
bool asItemInstanceHooked          = false;
bool workbenchUseHooked            = false;
bool baseUseItemHooked             = false;
bool blockClipHooked               = false;
bool getPlacementBlockHooked       = false;
bool startDestroyBlockHooked       = false;
bool survivalStartDestroyHooked    = false;
bool circuitEvaluateHooked         = false;
bool shulkerAllowedInSlotHooked    = false;
bool shulkerCanPushInItemHooked    = false;
bool dynamicAllowedInSlotHooked    = false;

std::atomic<ServerInteractHandler>              serverInteractHandler{nullptr};
std::atomic<ServerStatueInteractHandler>        serverStatueInteractHandler{nullptr};
std::atomic<ServerSuppressUseItemChecker>       serverSuppressUseItemChecker{nullptr};
std::atomic<ServerSlotUseHandler>               serverPegboardUseHandler{nullptr};
std::atomic<ServerSlotDestroyHandler>           serverPegboardDestroyHandler{nullptr};
std::atomic<ServerSlotUseHandler>               serverDisplayCaseUseHandler{nullptr};
std::atomic<ServerSlotDestroyHandler>           serverDisplayCaseDestroyHandler{nullptr};
std::atomic<ServerAmmoStorageUseHandler>        serverAmmoStorageUseHandler{nullptr};
std::atomic<ServerAmmoStorageComparatorHandler> serverAmmoStorageComparatorHandler{nullptr};
std::atomic<ServerTargetActorLoadHandler>       serverTargetActorLoadHandler{nullptr};

bool isClientSideActor(Actor const& actor) {
    ILevel const* level = actor.mLevel;
    return !level || level->isClientSide();
}

#ifdef TACZ_CLIENT
bool initBlockGraphicsHooked     = false;
bool reloadBlockTexturesHooked   = false;
bool useItemOnHooked             = false;
bool useItemHooked               = false;
bool survivalUseItemHooked       = false;

struct ActiveClientWorkbenchPlace {
    std::string      blockName;
    pack::ResourceId packId{"tacz", "gun_smith_table"};
    bool             active = false;
};
thread_local ActiveClientWorkbenchPlace activeClientPlace{};

constexpr auto ClientUseItemSuppressWindow = std::chrono::milliseconds(450);
std::mutex                            clientInteractMutex;
std::chrono::steady_clock::time_point suppressClientUseItemUntil{};

void recordClientWorkbenchInteract() {
    std::lock_guard lock(clientInteractMutex);
    suppressClientUseItemUntil = std::chrono::steady_clock::now() + ClientUseItemSuppressWindow;
}

bool shouldSuppressClientUseItem() {
    if (client::modal::isOpen()) return true;
    std::lock_guard lock(clientInteractMutex);
    return std::chrono::steady_clock::now() < suppressClientUseItemUntil;
}
#endif

bool shouldSuppressUseItem(Player const& player) {
    if (isClientSideActor(player)) {
#ifdef TACZ_CLIENT
        return shouldSuppressClientUseItem();
#else
        return false;
#endif
    }
    if (auto checker = serverSuppressUseItemChecker.load(std::memory_order_acquire)) {
        return checker(player);
    }
    return false;
}

struct PendingActorPackId {
    std::string                      blockName;
    pack::ResourceId                 packId{"tacz", "gun_smith_table"};
    std::chrono::steady_clock::time_point at{};
};

std::mutex                                                      pendingActorMutex;
std::map<std::tuple<int, int, int>, PendingActorPackId>         pendingActorPackIds;

constexpr auto PendingPackIdTtl = std::chrono::seconds(2);

struct PredictedPegboardColor {
    int                                   rgb = 0xFFFFFF;
    std::chrono::steady_clock::time_point at{};
};

std::mutex                                                      predictedPegboardMutex;
std::map<std::tuple<int, int, int>, PredictedPegboardColor>     predictedPegboardColors;
constexpr auto PredictedPegboardColorTtl = std::chrono::seconds(2);

void prunePredictedPegboardColorsLocked(std::chrono::steady_clock::time_point now) {
    for (auto it = predictedPegboardColors.begin(); it != predictedPegboardColors.end();) {
        if (now - it->second.at > PredictedPegboardColorTtl) {
            it = predictedPegboardColors.erase(it);
        } else {
            ++it;
        }
    }
}

struct TableBlockState {
    std::string cardinal = "north";
    int         part     = 0;
};

TableBlockState readTableState(Block const& block) {
    TableBlockState out;
    auto const& ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    if (states.contains("minecraft:cardinal_direction", Tag::String)) {
        out.cardinal = static_cast<std::string const&>(states["minecraft:cardinal_direction"]);
    }
    if (states.contains("tacz:part", Tag::Int)) {
        out.part = static_cast<int>(states["tacz:part"]);
    } else if (states.contains("tacz:part", Tag::Byte)) {
        out.part = static_cast<int>(states["tacz:part"]);
    }
    return out;
}

struct TargetBlockState {
    std::string cardinal = "north";
    int         part     = 0;
    bool        stand    = true;
};

TargetBlockState readTargetState(Block const& block) {
    TargetBlockState out;
    auto const& ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    if (states.contains("minecraft:cardinal_direction", Tag::String)) {
        out.cardinal = static_cast<std::string const&>(states["minecraft:cardinal_direction"]);
    }
    if (states.contains("tacz:part", Tag::Int)) {
        out.part = static_cast<int>(states["tacz:part"]);
    } else if (states.contains("tacz:part", Tag::Byte)) {
        out.part = static_cast<int>(states["tacz:part"]);
    }
    if (states.contains("tacz:stand", Tag::Byte)) {
        out.stand = static_cast<int>(states["tacz:stand"]) != 0;
    } else if (states.contains("tacz:stand", Tag::Int)) {
        out.stand = static_cast<int>(states["tacz:stand"]) != 0;
    }
    return out;
}

struct PegboardBlockState {
    std::string                  cardinal = "north";
    bool                         dyed     = false;
    model::blocks::PegboardShape shape    = model::blocks::PegboardShape::Straight;
};

PegboardBlockState readPegboardState(Block const& block) {
    PegboardBlockState out;
    auto const& ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    if (states.contains("minecraft:cardinal_direction", Tag::String)) {
        out.cardinal = static_cast<std::string const&>(states["minecraft:cardinal_direction"]);
    }
    if (states.contains("tacz:dyed", Tag::Byte)) {
        out.dyed = static_cast<int>(states["tacz:dyed"]) != 0;
    } else if (states.contains("tacz:dyed", Tag::Int)) {
        out.dyed = static_cast<int>(states["tacz:dyed"]) != 0;
    }
    if (states.contains("tacz:shape", Tag::String)) {
        out.shape = model::blocks::parsePegboardShape(static_cast<std::string const&>(states["tacz:shape"]));
    }
    return out;
}

struct DisplayCaseBlockState {
    std::string cardinal = "north";
    bool        locked   = true;
    bool        left     = false;
    bool        right    = false;
    bool        up       = false;
    bool        down     = false;
};

DisplayCaseBlockState readDisplayCaseState(Block const& block) {
    DisplayCaseBlockState out;
    auto const& ser = block.mSerializationId.get();
    if (!ser.contains("states", Tag::Compound)) return out;
    auto const& states = ser["states"].get<CompoundTag>();
    if (states.contains("minecraft:cardinal_direction", Tag::String)) {
        out.cardinal = static_cast<std::string const&>(states["minecraft:cardinal_direction"]);
    }
    auto readBool = [&](std::string_view key, bool fallback) {
        if (states.contains(key, Tag::Byte)) return static_cast<int>(states[key]) != 0;
        if (states.contains(key, Tag::Int)) return static_cast<int>(states[key]) != 0;
        return fallback;
    };
    out.locked = readBool("tacz:locked", true);
    out.left   = readBool("tacz:left", false);
    out.right  = readBool("tacz:right", false);
    out.up     = readBool("tacz:up", false);
    out.down   = readBool("tacz:down", false);
    return out;
}

bool canPlaceItemOnDisplay(ItemStackBase const& item) {
    if (item.isNull()) return false;
    bool const isGun  = nbt::readGun(item).has_value();
    bool const isAtt  = nbt::readAttachmentId(item).has_value();
    bool const isAmmo = nbt::readAmmoId(item).has_value();
    auto const cfg    = config::activeServerConfig();
    Item const* ptr   = item.mItem.get();
    return model::blocks::canPlaceOnPegboard(
        item.getTypeName(),
        isGun,
        isAtt,
        isAmmo,
        cfg.gunPegboardWhitelistItems,
        cfg.gunPegboardBlacklistItems,
        [&](std::string_view tag) { return ptr && ptr->hasTag(ItemTag{HashedString{tag}}); }
    );
}

bool isWithinHeightAndLoaded(BlockSource const& region, BlockPos const& pos) {
    return pos.y >= region.getMinHeight() && pos.y < region.getMaxHeight() && region.hasChunksAt(pos, 0, false);
}

std::string_view facingFaceToCardinal(uint8_t face) {
    switch (face) {
    case 2: return "north";
    case 3: return "south";
    case 4: return "west";
    case 5: return "east";
    default: return "north";
    }
}

BlockPos oppositeFaceOffset(uint8_t face) {
    switch (face) {
    case 0: return {0, 1, 0};
    case 1: return {0, -1, 0};
    case 2: return {0, 0, 1};
    case 3: return {0, 0, -1};
    case 4: return {1, 0, 0};
    case 5: return {-1, 0, 0};
    default: return {0, 0, 0};
    }
}

BlockPos offsetByCardinal(BlockPos const& pos, std::string_view cardinal) {
    auto const step = model::blocks::cardinalStep(cardinal);
    return BlockPos{pos.x + step.dx, pos.y, pos.z + step.dz};
}

BlockPos offsetByDir6(BlockPos const& pos, std::string_view dir) {
    if (dir == "up") return BlockPos{pos.x, pos.y + 1, pos.z};
    if (dir == "down") return BlockPos{pos.x, pos.y - 1, pos.z};
    return offsetByCardinal(pos, dir);
}

std::string_view oppositeDir6(std::string_view dir) {
    if (dir == "up") return "down";
    if (dir == "down") return "up";
    return model::blocks::oppositeCardinal(dir);
}

bool hasStraightPegboardConnection(BlockSource const& region, BlockPos const& pos, std::string_view facing) {
    if (!isWithinHeightAndLoaded(region, pos)) return false;
    auto const& block = region.getBlock(pos);
    if (!model::blocks::isPegboardBlockName(block.getTypeName())) return false;
    return readPegboardState(block).cardinal == facing;
}

model::blocks::PegboardShape computePegboardConnectedShape(
    BlockSource const& region,
    BlockPos const&    pos,
    std::string_view   facing
) {
    namespace mb            = model::blocks;
    BlockPos const frontPos = offsetByCardinal(pos, facing);
    if (isWithinHeightAndLoaded(region, frontPos)) {
        auto const& front = region.getBlock(frontPos);
        if (mb::isPegboardBlockName(front.getTypeName())) {
            auto const otherFacing = readPegboardState(front).cardinal;
            if (otherFacing == mb::counterClockwiseCardinal(facing)
                && !hasStraightPegboardConnection(region, offsetByCardinal(pos, mb::clockwiseCardinal(facing)), facing)) {
                return mb::PegboardShape::CornerLeft;
            }
            if (otherFacing == mb::clockwiseCardinal(facing)
                && !hasStraightPegboardConnection(
                    region, offsetByCardinal(pos, mb::counterClockwiseCardinal(facing)), facing
                )) {
                return mb::PegboardShape::CornerRight;
            }
        }
    }
    return mb::PegboardShape::Straight;
}

struct BlockPosLess {
    bool operator()(BlockPos const& a, BlockPos const& b) const {
        return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
    }
};

bool displayCaseFlagForDirConst(DisplayCaseBlockState const& st, std::string_view dir) {
    if (dir == "up") return st.up;
    if (dir == "down") return st.down;
    if (dir == model::blocks::counterClockwiseCardinal(st.cardinal)) return st.left;
    if (dir == model::blocks::clockwiseCardinal(st.cardinal)) return st.right;
    return false;
}

void queueConnectedDisplayCases(
    std::deque<BlockPos>&        queue,
    BlockPos const&              pos,
    DisplayCaseBlockState const& st
) {
    if (st.left) queue.push_back(offsetByDir6(pos, model::blocks::counterClockwiseCardinal(st.cardinal)));
    if (st.right) queue.push_back(offsetByDir6(pos, model::blocks::clockwiseCardinal(st.cardinal)));
    if (st.up) queue.push_back(BlockPos{pos.x, pos.y + 1, pos.z});
    if (st.down) queue.push_back(BlockPos{pos.x, pos.y - 1, pos.z});
}

std::set<BlockPos, BlockPosLess> collectConnectedDisplayCases(
    BlockSource const& region,
    BlockPos const&    start,
    std::string_view   facing
) {
    constexpr size_t                 kMaxGroup = 512;
    std::deque<BlockPos>             queue;
    std::set<BlockPos, BlockPosLess> checked;
    std::set<BlockPos, BlockPosLess> connected;
    queue.push_back(start);
    while (!queue.empty() && checked.size() < kMaxGroup) {
        BlockPos const pos = queue.front();
        queue.pop_front();
        if (!checked.insert(pos).second) continue;
        if (!isWithinHeightAndLoaded(region, pos)) continue;
        auto const& block = region.getBlock(pos);
        if (!model::blocks::isDisplayCaseBlockName(block.getTypeName())) continue;
        auto const st = readDisplayCaseState(block);
        if (st.cardinal != facing) continue;
        connected.insert(pos);
        queueConnectedDisplayCases(queue, pos, st);
    }
    return connected;
}

bool shouldAutoConnectDisplayCase(
    BlockSource const&                      region,
    BlockPos const&                         pos,
    std::string_view                        facing,
    std::string_view                        dir,
    std::set<BlockPos, BlockPosLess> const* forceConnected
) {
    BlockPos const npos = offsetByDir6(pos, dir);
    if (!isWithinHeightAndLoaded(region, npos)) return false;
    auto const& neighbor = region.getBlock(npos);
    if (!model::blocks::isDisplayCaseBlockName(neighbor.getTypeName())) return false;
    auto const nst = readDisplayCaseState(neighbor);
    if (nst.cardinal != facing) return false;
    if (forceConnected && forceConnected->contains(npos)) return true;
    return displayCaseFlagForDirConst(nst, oppositeDir6(dir));
}

Block const* findPegboardPerm(
    BlockType const&             type,
    std::string_view             cardinal,
    bool                         dyed,
    model::blocks::PegboardShape shape
) {
    Block const* matched = nullptr;
    type.forEachBlockPermutation([&](Block const& perm) {
        auto const st = readPegboardState(perm);
        if (st.cardinal == cardinal && st.dyed == dyed && st.shape == shape) {
            matched = &perm;
            return false;
        }
        return true;
    });
    return matched;
}

Block const* findDisplayCasePerm(BlockType const& type, DisplayCaseBlockState const& target) {
    Block const* matched = nullptr;
    type.forEachBlockPermutation([&](Block const& perm) {
        auto const st = readDisplayCaseState(perm);
        if (st.cardinal == target.cardinal && st.locked == target.locked && st.left == target.left
            && st.right == target.right && st.up == target.up && st.down == target.down) {
            matched = &perm;
            return false;
        }
        return true;
    });
    return matched;
}

struct ActiveUseItemOnHit {
    bool     active = false;
    BlockPos at{};
    Vec3     hit{};
};
thread_local ActiveUseItemOnHit activeUseItemOnHit{};

std::optional<int> resolveDisplaySlotFromHit(Block const& block, BlockPos const& pos, Vec3 const& hit) {
    namespace mb = model::blocks;
    glm::dvec3 localHit{
        static_cast<double>(hit.x),
        static_cast<double>(hit.y),
        static_cast<double>(hit.z),
    };
    if (localHit.x < -0.1 || localHit.x > 1.1 || localHit.y < -0.1 || localHit.y > 1.1 || localHit.z < -0.1
        || localHit.z > 1.1) {
        localHit.x -= static_cast<double>(pos.x);
        localHit.y -= static_cast<double>(pos.y);
        localHit.z -= static_cast<double>(pos.z);
    }
    std::string const& name = block.getTypeName();
    if (mb::isPegboardBlockName(name)) {
        auto const st = readPegboardState(block);
        return mb::pegboardHitToSlot(st.cardinal, st.shape, localHit);
    }
    if (mb::isDisplayCaseBlockName(name)) {
        auto const st = readDisplayCaseState(block);
        if (st.locked) return std::nullopt;
        return mb::displayCaseHitToSlot(st.cardinal, localHit);
    }
    return std::nullopt;
}

std::optional<int> computeAimedDisplaySlot(
    Player const&   player,
    BlockPos const& pos,
    Block const&    block
) {
    namespace mb = model::blocks;
    std::string const& name = block.getTypeName();
    // Avoid Actor::getEyePos() X/Z which carries Bedrock's native (+0.10, +0.10) player offset.
    Vec3 const         p      = player.getPosition();
    Vec3 const         eye    = player.getEyePos();
    Vec3 const         look   = player.getViewVector(1.0f);
    constexpr double   kReach = 6.5;
    glm::dvec3 const   localFrom{
        static_cast<double>(p.x) - static_cast<double>(pos.x),
        static_cast<double>(eye.y) - static_cast<double>(pos.y),
        static_cast<double>(p.z) - static_cast<double>(pos.z),
    };
    glm::dvec3 const localTo{
        localFrom.x + static_cast<double>(look.x) * kReach,
        localFrom.y + static_cast<double>(look.y) * kReach,
        localFrom.z + static_cast<double>(look.z) * kReach,
    };
    if (mb::isPegboardBlockName(name)) {
        auto const st  = readPegboardState(block);
        auto const hit = mb::rayClipBoxes(mb::pegboardShapeBoxes(st.cardinal, st.shape), localFrom, localTo);
        if (!hit.hit) return std::nullopt;
        return mb::pegboardHitToSlot(st.cardinal, st.shape, hit.localPos);
    }
    if (mb::isDisplayCaseBlockName(name)) {
        auto const st = readDisplayCaseState(block);
        if (st.locked) return std::nullopt;
        auto const hit = mb::rayClipBoxes(mb::displayCaseShapeBoxes(st.cardinal, false, true), localFrom, localTo);
        if (!hit.hit) return std::nullopt;
        return mb::displayCaseHitToSlot(st.cardinal, hit.localPos);
    }
    return std::nullopt;
}

bool isDisplaySlotOccupied(
    BlockSource const& region,
    BlockPos const&    pos,
    Block const&       block,
    int                slot
) {
    namespace mb = model::blocks;
    if (slot < 0) return false;
    auto const* actor = region.getBlockEntity(pos);
    if (!actor || actor->getType() != BlockActorType::DecoratedPot) return false;
    auto const& pot = static_cast<DecoratedPotBlockActor const&>(*actor);
    if (mb::isPegboardBlockName(block.getTypeName())) {
        if (slot >= 32) return false;
        auto const st = readPegboardState(block);
        if (!mb::isPegboardSlotActive(st.shape, slot)) return false;
        auto const encoded = mb::unpackSherdSlots(*pot.mSherdItemNames, mb::PegboardDataPrefix);
        if (!encoded) return false;
        auto const data = mb::decodePegboardData(*encoded);
        return data && data->slots[static_cast<size_t>(slot)].has_value();
    }
    if (mb::isDisplayCaseBlockName(block.getTypeName())) {
        if (slot >= 16) return false;
        auto const encoded = mb::unpackSherdSlots(*pot.mSherdItemNames, mb::DisplayCaseDataPrefix);
        if (!encoded) return false;
        auto const data = mb::decodeDisplayCaseData(*encoded);
        return data && data->slots[static_cast<size_t>(slot)].has_value();
    }
    return false;
}

BlockPos footOf(std::string_view blockName, BlockPos const& pos, TableBlockState const& state) {
    using namespace gun::workbench;
    switch (workbenchShapeForBlockName(blockName)) {
    case WorkbenchShape::OneByOne:
        return pos;
    case WorkbenchShape::OneByTwoVertical:
        return state.part == 0 ? pos : BlockPos{pos.x, pos.y - 1, pos.z};
    case WorkbenchShape::TwoByOneHorizontal: {
        if (state.part == 0) return pos;
        auto const off = footToHeadOffset(state.cardinal);
        return BlockPos{pos.x - off.dx, pos.y, pos.z - off.dz};
    }
    }
    return pos;
}

pack::ResourceId readPackIdFromRegion(BlockSource& region, BlockPos const& pos, Block const& block) {
    auto const& blockName = block.getTypeName();
    auto const  state     = readTableState(block);
    BlockPos const root   = footOf(blockName, pos, state);
    if (auto const* actor = region.getBlockEntity(root)) {
        if (auto parsed = readPackIdFromWorkbenchActor(*actor)) return *parsed;
    }
    if (root != pos) {
        if (auto const* actor = region.getBlockEntity(pos)) {
            if (auto parsed = readPackIdFromWorkbenchActor(*actor)) return *parsed;
        }
    }
    return gun::workbench::defaultPackBlockIdForBlockName(blockName);
}

void prunePendingPackIdsLocked(std::chrono::steady_clock::time_point now) {
    for (auto it = pendingActorPackIds.begin(); it != pendingActorPackIds.end();) {
        if (now - it->second.at > PendingPackIdTtl) {
            it = pendingActorPackIds.erase(it);
        } else {
            ++it;
        }
    }
}

void clearPendingWorkbenchActorPackId(BlockPos const& pos) {
    std::lock_guard lock(pendingActorMutex);
    pendingActorPackIds.erase({pos.x, pos.y, pos.z});
}

BlockType const* configureSingleBlockType(
    std::string_view id,
    int              maxStackSize,
    Block const*     occlusionDonorPerm,
    BlockGraphics*   gfxPtr,
    bool             isFullOpaqueCube = false
) {
    auto const registry = ItemRegistryManager::getItemRegistry();
    if (!registry.mWeakRegistry.expired()) {
        if (auto item = registry.getItem(HashedString{id})) {
            const_cast<Item*>(item.get())->mMaxStackSize = static_cast<uchar>(std::clamp(maxStackSize, 1, 64));
        }
    }
    auto const* typeConst = BlockTypeRegistry::get().lookupByName(HashedString{id});
    if (!typeConst) return nullptr;
    auto* blockType                          = const_cast<BlockType*>(typeConst);
    blockType->mBlockEntityType              = BlockActorType::DecoratedPot;
    blockType->mIsOpaqueFullBlock            = isFullOpaqueCube;
    blockType->mRenderLayerCanRenderAsOpaque = isFullOpaqueCube;
    blockType->mLightBlock                   = Brightness{static_cast<uchar>(isFullOpaqueCube ? 15 : 0)};
    blockType->mTranslucency                 = isFullOpaqueCube ? 0.0f : 1.0f;
    uint64_t props                           = static_cast<uint64_t>(blockType->mProperties);
    if (isFullOpaqueCube) {
        props |= static_cast<uint64_t>(BlockProperty::CubeShaped);
        props |= static_cast<uint64_t>(BlockProperty::TopSolidBlocking);
    } else {
        props &= ~static_cast<uint64_t>(BlockProperty::CubeShaped);
        props &= ~static_cast<uint64_t>(BlockProperty::TopSolidBlocking);
    }
    blockType->mProperties = static_cast<BlockProperty>(props);
    blockType->forEachBlockPermutation([occlusionDonorPerm, gfxPtr, isFullOpaqueCube](Block const& permConst) {
        auto& perm                                = const_cast<Block&>(permConst);
        perm.mDirectData->mUseNewTessellation     = false;
        perm.mDirectData->mBlockGeometryComponent = nullptr;
        perm.mDirectData->mIsOpaqueFullBlock      = isFullOpaqueCube;
        perm.mDirectData->mIsFullBlock            = isFullOpaqueCube;
        perm.mDirectData->mLight                  = Brightness{static_cast<uchar>(isFullOpaqueCube ? 15 : 0)};
        if (occlusionDonorPerm) {
            perm.mDirectData->mOcclusionShapeHandle        = occlusionDonorPerm->mDirectData->mOcclusionShapeHandle;
            perm.mDirectData->mOcclusionShapeHandlesByFace = occlusionDonorPerm->mDirectData->mOcclusionShapeHandlesByFace;
            perm.mCachedComponentData->mIsSolid            = occlusionDonorPerm->mCachedComponentData->mIsSolid;
            perm.mCachedComponentData->mOcclusionType      = occlusionDonorPerm->mCachedComponentData->mOcclusionType;
        } else {
            perm.mCachedComponentData->mIsSolid       = isFullOpaqueCube;
            perm.mCachedComponentData->mOcclusionType = BlockOcclusionType::Unknown;
        }
#ifdef TACZ_CLIENT
        if (gfxPtr) {
            if (auto* clientData = static_cast<ClientBlockData*>(perm.mClientData.get())) {
                clientData->mBlockGraphics = gfxPtr;
            }
        }
#else
        (void)gfxPtr;
#endif
        return true;
    });
    return typeConst;
}

void configureWorkbenchBlockType() {
    auto firstPerm = [](std::string_view name) -> Block const* {
        Block const* found = nullptr;
        if (auto const* t = BlockTypeRegistry::get().lookupByName(HashedString{name})) {
            t->forEachBlockPermutation([&](Block const& perm) {
                found = &perm;
                return false;
            });
        }
        return found;
    };
    Block const* potPerm       = firstPerm("minecraft:decorated_pot");
    Block const* ironBlockPerm = firstPerm("minecraft:iron_block");
    for (size_t i = 0; i < WorkbenchBlocks.size(); ++i) {
        BlockGraphics* gfx = nullptr;
#ifdef TACZ_CLIENT
        gfx = workbenchBlockGraphics[i];
#endif
        configureSingleBlockType(WorkbenchBlocks[i].id, 1, potPerm, gfx);
    }
    BlockGraphics* targetGfx       = nullptr;
    BlockGraphics* statueGfx       = nullptr;
    BlockGraphics* gunPegboardGfx  = nullptr;
    BlockGraphics* glowPegboardGfx = nullptr;
    BlockGraphics* displayCaseGfx  = nullptr;
    std::array<BlockGraphics*, 3> ammoGfx{};
#ifdef TACZ_CLIENT
    targetGfx       = targetBlockGraphics;
    statueGfx       = statueBlockGraphics;
    gunPegboardGfx  = gunPegboardBlockGraphics;
    glowPegboardGfx = glowPegboardBlockGraphics;
    displayCaseGfx  = displayCaseBlockGraphics;
    ammoGfx         = ammoStorageBlockGraphics;
#endif
    configureSingleBlockType(model::blocks::TargetBlockName, 64, potPerm, targetGfx);
    configureSingleBlockType(model::blocks::StatueBlockName, 64, potPerm, statueGfx);
    configureSingleBlockType(model::blocks::GunPegboardBlockName, 64, potPerm, gunPegboardGfx);
    configureSingleBlockType(model::blocks::GlowGunPegboardBlockName, 64, potPerm, glowPegboardGfx);
    configureSingleBlockType(model::blocks::GunDisplayCaseBlockName, 64, potPerm, displayCaseGfx);
    configureSingleBlockType(
        model::blocks::AmmoStorageBlockName, 1, ironBlockPerm ? ironBlockPerm : potPerm, ammoGfx[0], true
    );
    configureSingleBlockType(
        model::blocks::AmmoStorageGoldBlockName, 1, ironBlockPerm ? ironBlockPerm : potPerm, ammoGfx[1], true
    );
    configureSingleBlockType(
        model::blocks::AmmoStorageDiamondBlockName, 1, ironBlockPerm ? ironBlockPerm : potPerm, ammoGfx[2], true
    );
}

std::shared_ptr<BlockActor> makeWorkbenchBlockActor(BlockType const& block, BlockPos const& pos, bool usePending) {
    auto actor = std::make_shared<DecoratedPotBlockActor>(pos);
    std::string const& blockName = block.getTypeName();
    bool const isLargeRender = model::blocks::isTaczDecorationBlockName(blockName)
                            || model::blocks::isPegboardBlockName(blockName)
                            || model::blocks::isDisplayCaseBlockName(blockName);
    actor->setAABB(AABB{
        Vec3{static_cast<float>(pos.x - (isLargeRender ? 2 : 1)), static_cast<float>(pos.y), static_cast<float>(pos.z - (isLargeRender ? 2 : 1))},
        Vec3{static_cast<float>(pos.x + 2), static_cast<float>(pos.y + 2), static_cast<float>(pos.z + 2)}
    });
    if (usePending && gun::workbench::isWorkbenchBlockName(block.getTypeName())) {
        auto pendingId = lookupPendingWorkbenchActorPackId(pos, block.getTypeName());
#ifdef TACZ_CLIENT
        if (!pendingId && activeClientPlace.active && activeClientPlace.blockName == block.getTypeName()) {
            pendingId = activeClientPlace.packId;
            registerPendingWorkbenchActorPackId(pos, block.getTypeName(), *pendingId);
        }
#endif
        if (pendingId) {
            applyPackIdToWorkbenchActor(*actor, *pendingId);
        }
    }
    return actor;
}

LL_TYPE_INSTANCE_HOOK(
    LoadWorkbenchBlockDefHook,
    ll::memory::HookPriority::Normal,
    BlockDefinitionGroup,
    &BlockDefinitionGroup::loadResources,
    void,
    ResourcePackManager const&                       resourcePackManager,
    Experiments const&                               experiments,
    Bedrock::NonOwnerPointer<LinkedAssetValidator> validator
) {
    origin(resourcePackManager, experiments, validator);
    try {
        struct PackCandidate {
            size_t                             index{};
            bool                               isTaczBp = false;
            std::tuple<uint16, uint16, uint16> minEngineVer{};
        };
        auto const taczBpUuid = mce::UUID::tryFromString("5b984bb6-ecdd-4135-a04b-151c0a230eb3");
        std::vector<PackCandidate> candidates;
        size_t                     packIdx = 0;
        resourcePackManager.iteratePacks([&](PackInstance const& pack) {
            PackLoadContext ctx(pack, experiments, validator);
            auto const&     sv       = ctx.mMinEngineVersion->mSemVersion.get();
            bool const      isTaczBp = taczBpUuid && (pack.mPackReport->mIdentity->mId.get() == *taczBpUuid);
            candidates.push_back(PackCandidate{packIdx++, isTaczBp, {sv.mMajor, sv.mMinor, sv.mPatch}});
        });
        std::stable_sort(candidates.begin(), candidates.end(), [](PackCandidate const& a, PackCandidate const& b) {
            if (a.isTaczBp != b.isTaczBp) return a.isTaczBp > b.isTaczBp;
            return a.minEngineVer > b.minEngineVer;
        });

        auto injectJson = [&](std::string_view id, std::string_view resPathStr, std::string const& defJson) {
            bool injected        = false;
            int  assignedBlockId = -1;
            for (PackCandidate const& cand : candidates) {
                if (injected) break;
                size_t curIdx = 0;
                resourcePackManager.iteratePacks([&](PackInstance const& pack) {
                    if (injected || curIdx++ != cand.index) return;
                    PackLoadContext ctx(pack, experiments, validator);
                    Core::PathBuffer<std::string> resPath{std::string{resPathStr}};
                    if (auto def = this->loadResource(defJson, resPath, "tacz", ctx)) {
                        int& blockId = def->mDescription->mVanillaBlockData->mBlockID;
                        if (blockId < 0) {
                            blockId = this->mLastBlockId++;
                        }
                        assignedBlockId = blockId;
                        std::string key = def->mDescription->mIdentifier.get();
                        if (key.empty()) key = std::string{id};
                        (*this->mBlockDefinitions)[std::move(key)] = std::move(def);
                        injected = true;
                    }
                });
            }
            return std::pair{injected, assignedBlockId};
        };

        for (auto const& spec : WorkbenchBlocks) {
            if (!this->tryGetBlockDefinition(std::string{spec.id})) {
                auto [injected, assignedBlockId] =
                    injectJson(spec.id, spec.resourcePath, workbenchBlockDefinitionJson(spec, true));
                if (!injected) {
                    logger().warn("[wb-block] {} 1.21.120 movable rejected; falling back to 1.21.80", spec.id);
                    std::tie(injected, assignedBlockId) =
                        injectJson(spec.id, spec.resourcePath, workbenchBlockDefinitionJson(spec, false));
                }
                logger().info(
                    "[wb-block] BlockDefinitionGroup::loadResources injected={} id={} blockId={} defs={}",
                    injected,
                    spec.id,
                    assignedBlockId,
                    this->mBlockDefinitions->size()
                );
            }
        }
        if (!this->tryGetBlockDefinition(std::string{model::blocks::TargetBlockName})) {
            auto [injected, assignedBlockId] = injectJson(
                model::blocks::TargetBlockName, "blocks/target.json", targetBlockDefinitionJson(true, true)
            );
            bool redstoneOk  = injected;
            bool multiColOk  = injected;
            if (!injected) {
                logger().warn("[wb-block] target 1.26.20 multi-box rejected; falling back to 1.21.120 single box");
                multiColOk = false;
                std::tie(injected, assignedBlockId) = injectJson(
                    model::blocks::TargetBlockName, "blocks/target.json", targetBlockDefinitionJson(true, false)
                );
                redstoneOk = injected;
            }
            if (!injected) {
                logger().warn("[wb-block] target redstone_producer rejected; falling back to 1.21.80");
                redstoneOk = false;
                multiColOk = false;
                std::tie(injected, assignedBlockId) = injectJson(
                    model::blocks::TargetBlockName, "blocks/target.json", targetBlockDefinitionJson(false, false)
                );
            }
            logger().info(
                "[wb-block] BlockDefinitionGroup::loadResources injected={} id={} blockId={} redstone={} multiCollision={} defs={}",
                injected,
                model::blocks::TargetBlockName,
                assignedBlockId,
                redstoneOk,
                multiColOk,
                this->mBlockDefinitions->size()
            );
        }
        if (!this->tryGetBlockDefinition(std::string{model::blocks::StatueBlockName})) {
            auto [injected, assignedBlockId] =
                injectJson(model::blocks::StatueBlockName, "blocks/statue.json", statueBlockDefinitionJson(true));
            if (!injected) {
                logger().warn("[wb-block] statue 1.21.120 movable rejected; falling back to 1.21.80");
                std::tie(injected, assignedBlockId) =
                    injectJson(model::blocks::StatueBlockName, "blocks/statue.json", statueBlockDefinitionJson(false));
            }
            logger().info(
                "[wb-block] BlockDefinitionGroup::loadResources injected={} id={} blockId={} defs={}",
                injected,
                model::blocks::StatueBlockName,
                assignedBlockId,
                this->mBlockDefinitions->size()
            );
        }
        for (auto const& [pegId, resPath, lightLvl] :
             std::array<std::tuple<std::string_view, std::string_view, int>, 2>{{
                 {model::blocks::GunPegboardBlockName, "blocks/gun_pegboard.json", 0},
                 {model::blocks::GlowGunPegboardBlockName, "blocks/glow_gun_pegboard.json", 10},
             }}) {
            if (!this->tryGetBlockDefinition(std::string{pegId})) {
                auto [injected, assignedBlockId] =
                    injectJson(pegId, resPath, pegboardBlockDefinitionJson(pegId, lightLvl, true, true));
                bool multiOk = injected;
                if (!injected) {
                    logger().warn("[wb-block] {} 1.26.20 multi-box rejected; falling back to 1.21.120", pegId);
                    multiOk = false;
                    std::tie(injected, assignedBlockId) =
                        injectJson(pegId, resPath, pegboardBlockDefinitionJson(pegId, lightLvl, false, true));
                }
                if (!injected) {
                    logger().warn("[wb-block] {} 1.21.120 movable rejected; falling back to 1.21.80", pegId);
                    std::tie(injected, assignedBlockId) =
                        injectJson(pegId, resPath, pegboardBlockDefinitionJson(pegId, lightLvl, false, false));
                }
                logger().info(
                    "[wb-block] BlockDefinitionGroup::loadResources injected={} id={} blockId={} multiCollision={} defs={}",
                    injected,
                    pegId,
                    assignedBlockId,
                    multiOk,
                    this->mBlockDefinitions->size()
                );
            }
        }
        if (!this->tryGetBlockDefinition(std::string{model::blocks::GunDisplayCaseBlockName})) {
            auto [injected, assignedBlockId] = injectJson(
                model::blocks::GunDisplayCaseBlockName,
                "blocks/gun_display_case.json",
                displayCaseBlockDefinitionJson(true, true)
            );
            bool multiOk = injected;
            if (!injected) {
                logger().warn("[wb-block] gun_display_case 1.26.20 multi-box rejected; falling back to 1.21.120");
                multiOk = false;
                std::tie(injected, assignedBlockId) = injectJson(
                    model::blocks::GunDisplayCaseBlockName,
                    "blocks/gun_display_case.json",
                    displayCaseBlockDefinitionJson(false, true)
                );
            }
            if (!injected) {
                logger().warn("[wb-block] gun_display_case 1.21.120 movable rejected; falling back to 1.21.80");
                std::tie(injected, assignedBlockId) = injectJson(
                    model::blocks::GunDisplayCaseBlockName,
                    "blocks/gun_display_case.json",
                    displayCaseBlockDefinitionJson(false, false)
                );
            }
            logger().info(
                "[wb-block] BlockDefinitionGroup::loadResources injected={} id={} blockId={} multiCollision={} defs={}",
                injected,
                model::blocks::GunDisplayCaseBlockName,
                assignedBlockId,
                multiOk,
                this->mBlockDefinitions->size()
            );
        }
        for (auto const& [ammoId, resPath, mapColor] :
             std::array<std::tuple<std::string_view, std::string_view, std::string_view>, 3>{{
                 {model::blocks::AmmoStorageBlockName, "blocks/ammo_storage.json", "#707070"},
                 {model::blocks::AmmoStorageGoldBlockName, "blocks/ammo_storage_gold.json", "#E5B82E"},
                 {model::blocks::AmmoStorageDiamondBlockName, "blocks/ammo_storage_diamond.json", "#4CE0D2"},
             }}) {
            if (!this->tryGetBlockDefinition(std::string{ammoId})) {
                auto [injected, assignedBlockId] =
                    injectJson(ammoId, resPath, ammoStorageBlockDefinitionJson(ammoId, mapColor, true));
                if (!injected) {
                    logger().warn("[wb-block] {} 1.21.120 movable rejected; falling back to 1.21.80", ammoId);
                    std::tie(injected, assignedBlockId) =
                        injectJson(ammoId, resPath, ammoStorageBlockDefinitionJson(ammoId, mapColor, false));
                }
                logger().info(
                    "[wb-block] BlockDefinitionGroup::loadResources injected={} id={} blockId={} defs={}",
                    injected,
                    ammoId,
                    assignedBlockId,
                    this->mBlockDefinitions->size()
                );
            }
        }
        configureWorkbenchBlockType();
        tacz::block::crafting::registerDyeTags();
    } catch (std::exception const& e) {
        logger().error("[wb-block] loadResources hook failed: {}", e.what());
    } catch (...) {
        logger().error("[wb-block] loadResources hook failed: unknown exception");
    }
}

LL_TYPE_INSTANCE_HOOK(
    DigestWorkbenchServerBlocksHook,
    ll::memory::HookPriority::Normal,
    BlockDefinitionGroup,
    &BlockDefinitionGroup::digestServerBlockProperties,
    void,
    std::vector<ServerBlockProperty> const& blocks
) {
    origin(blocks);
    try {
        configureWorkbenchBlockType();
        tacz::block::crafting::registerDyeTags();
        size_t presentCount = 0;
        for (auto const& prop : blocks) {
            if (gun::workbench::isWorkbenchBlockName(prop.mName.get())) {
                ++presentCount;
            }
        }
        size_t registeredCount = 0;
        for (auto const& spec : WorkbenchBlocks) {
            if (BlockTypeRegistry::get().lookupByName(HashedString{spec.id}) != nullptr) {
                ++registeredCount;
            }
        }
        logger().info(
            "[wb-block] digestServerBlockProperties blocks={} workbenchProps={}/{} registered={}/{}",
            blocks.size(),
            presentCount,
            WorkbenchBlocks.size(),
            registeredCount,
            WorkbenchBlocks.size()
        );
    } catch (std::exception const& e) {
        logger().error("[wb-block] digestServerBlockProperties hook failed: {}", e.what());
    } catch (...) {
        logger().error("[wb-block] digestServerBlockProperties hook failed: unknown exception");
    }
}

LL_TYPE_INSTANCE_HOOK(
    CacheWorkbenchBlockDataHook,
    ll::memory::HookPriority::Normal,
    BlockPalette,
    &BlockPalette::cacheBlockComponentData,
    void
) {
    origin();
    try {
        configureWorkbenchBlockType();
        tacz::block::crafting::registerDyeTags();
        static std::atomic<bool> loggedOnce{false};
        if (!loggedOnce.exchange(true)) {
            size_t registeredCount = 0;
            for (auto const& spec : WorkbenchBlocks) {
                if (BlockTypeRegistry::get().lookupByName(HashedString{spec.id}) != nullptr) {
                    ++registeredCount;
                }
            }
#ifdef TACZ_CLIENT
            logger().info(
                "[wb-render] cacheBlockComponentData configured registered={}/{} graphics={}",
                registeredCount,
                WorkbenchBlocks.size(),
                workbenchBlockGraphics[0] != nullptr
            );
#else
            logger().info("[wb-block] cacheBlockComponentData configured registered={}/{}", registeredCount, WorkbenchBlocks.size());
#endif
        }
    } catch (std::exception const& e) {
        logger().error("[wb-block] cacheBlockComponentData hook failed: {}", e.what());
    } catch (...) {
        logger().error("[wb-block] cacheBlockComponentData hook failed: unknown exception");
    }
}

#ifdef TACZ_CLIENT
static_assert(std::is_same_v<
              decltype(&BlockGraphics::initBlocks),
              void (*)(ResourcePackManager&, Experiments const&)>);
static_assert(std::is_same_v<
              decltype(&BlockGraphics::reloadBlockTextures),
              void (*)(ResourcePackManager&, Experiments const&)>);

BlockGraphics const* firstBlockGraphicsFor(std::string_view blockId) {
    BlockGraphics const* found = nullptr;
    if (auto const* t = BlockTypeRegistry::get().lookupByName(HashedString{blockId})) {
        t->forEachBlockPermutation([&](Block const& perm) {
            found = BlockGraphics::getForBlock(perm);
            return false;
        });
    }
    return found;
}

void applyDonorTextures(BlockGraphics& gfx, BlockGraphics const* texDonor, std::string_view fallbackTex) {
    if (texDonor && !texDonor->mTextureItems->empty()) {
        gfx.mTextureItems->clear();
        gfx.mTextureItems->reserve(texDonor->mTextureItems->size());
        for (auto const& ti : *texDonor->mTextureItems) {
            gfx.mTextureItems->push_back(ti);
        }
        gfx.mIconTextureIndex = texDonor->mIconTextureIndex;
    } else {
        std::string tex(fallbackTex);
        gfx.setTextureItem(tex, tex, tex, tex, tex, tex);
    }
}

void reapplyCustomBlockGraphicsTextures() {
    BlockGraphics const* oakPlanksGfx = firstBlockGraphicsFor("minecraft:oak_planks");
    BlockGraphics const* stoneGfx     = firstBlockGraphicsFor("minecraft:stone");
    BlockGraphics const* ironGfx      = firstBlockGraphicsFor("minecraft:iron_block");

    static bool loggedDonor = false;
    if (!loggedDonor) {
        loggedDonor = true;
        TaczMod::getInstance().getSelf().getLogger().info(
            "[block-gfx] donors oakPlanks={} stone={} ironBlock={} ironItems={}",
            oakPlanksGfx != nullptr,
            stoneGfx != nullptr,
            ironGfx != nullptr,
            ironGfx ? ironGfx->mTextureItems->size() : 0
        );
    }

    for (size_t i = 0; i < WorkbenchBlocks.size(); ++i) {
        if (workbenchBlockGraphics[i]) {
            applyDonorTextures(*workbenchBlockGraphics[i], oakPlanksGfx, "planks");
        }
    }
    if (targetBlockGraphics) applyDonorTextures(*targetBlockGraphics, oakPlanksGfx, "planks");
    if (statueBlockGraphics) applyDonorTextures(*statueBlockGraphics, stoneGfx, "stone");
    if (gunPegboardBlockGraphics) applyDonorTextures(*gunPegboardBlockGraphics, ironGfx, "iron_block");
    if (glowPegboardBlockGraphics) applyDonorTextures(*glowPegboardBlockGraphics, ironGfx, "iron_block");
    if (displayCaseBlockGraphics) applyDonorTextures(*displayCaseBlockGraphics, ironGfx, "iron_block");
    for (auto* ammoGfx : ammoStorageBlockGraphics) {
        if (ammoGfx) applyDonorTextures(*ammoGfx, ironGfx, "iron_block");
    }
}

LL_TYPE_STATIC_HOOK(
    InitWorkbenchBlockGraphicsHook,
    ll::memory::HookPriority::Normal,
    BlockGraphics,
    &BlockGraphics::initBlocks,
    void,
    ResourcePackManager& packManager,
    Experiments const&   experiments
) {
    origin(packManager, experiments);
    try {
        std::unordered_map<HashedString, std::vector<Json::Value>> emptyDataValues;
        auto registerDecoGfx = [&](std::string_view id, std::string_view sound) {
            auto& gfx = BlockGraphics::registerBlockGraphics(
                emptyDataValues,
                HashedString{id},
                BlockShape::BlockActorRendererOnly
            );
            gfx.mSoundType = std::string{sound};
            return &gfx;
        };
        for (size_t i = 0; i < WorkbenchBlocks.size(); ++i) {
            workbenchBlockGraphics[i] = registerDecoGfx(WorkbenchBlocks[i].id, "wood");
        }
        targetBlockGraphics         = registerDecoGfx(model::blocks::TargetBlockName, "wood");
        statueBlockGraphics         = registerDecoGfx(model::blocks::StatueBlockName, "stone");
        gunPegboardBlockGraphics    = registerDecoGfx(model::blocks::GunPegboardBlockName, "metal");
        glowPegboardBlockGraphics   = registerDecoGfx(model::blocks::GlowGunPegboardBlockName, "metal");
        displayCaseBlockGraphics    = registerDecoGfx(model::blocks::GunDisplayCaseBlockName, "glass");
        ammoStorageBlockGraphics[0] = registerDecoGfx(model::blocks::AmmoStorageBlockName, "metal");
        ammoStorageBlockGraphics[1] = registerDecoGfx(model::blocks::AmmoStorageGoldBlockName, "metal");
        ammoStorageBlockGraphics[2] = registerDecoGfx(model::blocks::AmmoStorageDiamondBlockName, "metal");
        reapplyCustomBlockGraphicsTextures();
        configureWorkbenchBlockType();
        logger().info(
            "[wb-render] BlockGraphics::initBlocks registered {} workbenches + target + statue + 2 pegboards + display_case + 3 ammo_storage",
            WorkbenchBlocks.size()
        );
    } catch (std::exception const& e) {
        logger().error("[wb-render] BlockGraphics::initBlocks failed: {}", e.what());
    } catch (...) {
        logger().error("[wb-render] BlockGraphics::initBlocks failed: unknown exception");
    }
}

LL_TYPE_STATIC_HOOK(
    ReloadWorkbenchBlockTexturesHook,
    ll::memory::HookPriority::Normal,
    BlockGraphics,
    &BlockGraphics::reloadBlockTextures,
    void,
    ResourcePackManager& packManager,
    Experiments const&   experiments
) {
    origin(packManager, experiments);
    try {
        reapplyCustomBlockGraphicsTextures();
    } catch (std::exception const& e) {
        logger().error("[wb-render] BlockGraphics::reloadBlockTextures failed: {}", e.what());
    } catch (...) {
        logger().error("[wb-render] BlockGraphics::reloadBlockTextures failed: unknown exception");
    }
}
#endif

LL_TYPE_STATIC_HOOK(
    CreateWorkbenchBlockActorHook,
    ll::memory::HookPriority::Normal,
    ll::memory::Hook,
    &VanillaBlockActorFactory::createBlockActor,
    std::shared_ptr<BlockActor>,
    BlockPos const&  pos,
    BlockType const& block
) {
    if (isRegisteredCustomBlockName(block.getTypeName())) {
        try {
            auto actor = makeWorkbenchBlockActor(block, pos, true);
            static std::atomic<int> traceCount{0};
            if (traceCount.fetch_add(1) < 4) {
                auto const pack = readPackIdFromWorkbenchActor(*actor);
                logger().info(
                    "[wb-actor] createBlockActor {} type={} at ({},{},{}) pack={}",
                    block.getTypeName(),
                    static_cast<int>(block.getBlockEntityType()),
                    pos.x,
                    pos.y,
                    pos.z,
                    pack ? pack->toString() : std::string{"none"}
                );
            }
            return actor;
        } catch (std::exception const& e) {
            logger().error("[wb-actor] createBlockActor failed: {}", e.what());
        } catch (...) {
            logger().error("[wb-actor] createBlockActor failed: unknown exception");
        }
    }
    return origin(pos, block);
}

LL_TYPE_STATIC_HOOK(
    LoadWorkbenchBlockActorHook,
    ll::memory::HookPriority::Normal,
    BlockActor,
    static_cast<LoadStaticFn>(&BlockActor::loadStatic),
    std::shared_ptr<BlockActor>,
    BlockType const&   block,
    BlockPos const&    pos,
    ILevel&            level,
    CompoundTag const& tag,
    DataLoadHelper&    dataLoadHelper
) {
    if (isRegisteredCustomBlockName(block.getTypeName())) {
        try {
            auto actor = makeWorkbenchBlockActor(block, pos, false);
            actor->load(level, tag, dataLoadHelper);
            if (!level.isClientSide() && block.getTypeName() == model::blocks::TargetBlockName) {
                if (auto fn = serverTargetActorLoadHandler.load(std::memory_order_acquire)) {
                    fn(pos, *actor);
                }
            }
            if (readPackIdFromWorkbenchActor(*actor)) {
                clearPendingWorkbenchActorPackId(pos);
            } else if (auto pendingId = lookupPendingWorkbenchActorPackId(pos, block.getTypeName())) {
                applyPackIdToWorkbenchActor(*actor, *pendingId);
            }
            static std::atomic<bool> loggedOnce{false};
            if (!loggedOnce.exchange(true)) {
                logger().info(
                    "[wb-actor] loadStatic {} type={} at ({},{},{})",
                    block.getTypeName(),
                    static_cast<int>(block.getBlockEntityType()),
                    pos.x,
                    pos.y,
                    pos.z
                );
            }
            return actor;
        } catch (std::exception const& e) {
            logger().error("[wb-actor] loadStatic failed: {}", e.what());
        } catch (...) {
            logger().error("[wb-actor] loadStatic failed: unknown exception");
        }
    }
    return origin(block, pos, level, tag, dataLoadHelper);
}

LL_TYPE_INSTANCE_HOOK(
    WorkbenchAsItemInstanceHook,
    ll::memory::HookPriority::Normal,
    Block,
    &Block::asItemInstance,
    ItemInstance,
    BlockSource&    region,
    BlockPos const& position,
    bool            withData
) {
    ItemInstance result = origin(region, position, withData);
    if (result.isNull()) return result;
    std::string const& blockName = this->getTypeName();
    if (gun::workbench::isWorkbenchBlockName(blockName)) {
        auto const packId = readPackIdFromRegion(region, position, *this);
        auto       tag    = std::make_unique<CompoundTag>();
        (*tag)["BlockId"] = StringTag{packId.toString()};
        result.setUserData(std::move(tag));
    } else if (model::blocks::isTargetBlockName(blockName)) {
        auto const     state   = readTableState(*this);
        BlockPos const rootPos = state.part == 0 ? position : BlockPos{position.x, position.y - 1, position.z};
        if (auto const* actor = region.getBlockEntity(rootPos); actor && actor->getType() == BlockActorType::DecoratedPot) {
            auto const& pot     = static_cast<DecoratedPotBlockActor const&>(*actor);
            auto const& vanilla = static_cast<VanillaBlockActor const&>(*actor);
            std::optional<std::string> customName = model::blocks::decodeTargetName(pot.mSherdItemNames->at(0));
            if (!customName && vanilla.hasCustomName() && !vanilla.getCustomName().mUnredactedString.empty()) {
                customName = vanilla.getCustomName().mUnredactedString;
            }
            if (customName && !customName->empty()) {
                auto tag = std::make_unique<CompoundTag>();
                CompoundTag display;
                display["Name"]   = StringTag{*customName};
                (*tag)["display"] = std::move(display);
                result.setUserData(std::move(tag));
            }
        }
    } else if (model::blocks::isPegboardBlockName(blockName)) {
        if (auto const* actor = region.getBlockEntity(position); actor && actor->getType() == BlockActorType::DecoratedPot) {
            auto const& pot = static_cast<DecoratedPotBlockActor const&>(*actor);
            if (auto encoded = model::blocks::unpackSherdSlots(*pot.mSherdItemNames, model::blocks::PegboardDataPrefix)) {
                if (auto data = model::blocks::decodePegboardData(*encoded); data && data->color) {
                    auto tag = result.mUserData ? result.mUserData->clone() : std::make_unique<CompoundTag>();
                    (*tag)[PegboardColorNbtKey] = IntTag{*data->color & 0xFFFFFF};
                    result.setUserData(std::move(tag));
                }
            }
        }
    } else if (model::blocks::isAmmoStorageBlockName(blockName)) {
        if (withData) {
            if (auto const* actor = region.getBlockEntity(position);
                actor && actor->getType() == BlockActorType::DecoratedPot) {
                auto const& pot = static_cast<DecoratedPotBlockActor const&>(*actor);
                constexpr std::string_view kAmmoPrefix = "tacz_ammo:";
                if (auto encoded = model::blocks::unpackSherdSlots(*pot.mSherdItemNames, kAmmoPrefix)) {
                    std::string_view const jsonView = std::string_view(*encoded).substr(kAmmoPrefix.size());
                    if (auto state = model::ammostorage::decodeJson(jsonView, model::blocks::ammoStorageCapacityStacks(blockName));
                        state && !state->entries.empty()) {
                        auto tag = result.mUserData ? result.mUserData->clone() : std::make_unique<CompoundTag>();
                        (*tag)[AmmoStorageNbtKey] = StringTag{model::ammostorage::encodeJson(*state)};
                        result.setUserData(std::move(tag));
                    }
                }
            }
        }
    }
    return result;
}

LL_TYPE_INSTANCE_HOOK(
    WorkbenchBlockUseHook,
    ll::memory::HookPriority::Normal,
    Block,
    &Block::use,
    bool,
    Player&             player,
    BlockPos const&     pos,
    uchar               face,
    HandSlot            handSlot,
    std::optional<Vec3> hit
) {
    std::string const& blockName = this->getTypeName();
    bool const         shiftHeld = isShiftInputHeld(player);
    if (!shiftHeld && gun::workbench::isWorkbenchBlockName(blockName)) {
        if (isClientSideActor(player)) {
#ifdef TACZ_CLIENT
            recordClientWorkbenchInteract();
#endif
            return true;
        }
        if (auto handler = serverInteractHandler.load(std::memory_order_acquire)) {
            handler(player, pos, *this);
            return true;
        }
    }
    if (!shiftHeld && model::blocks::isStatueBlockName(blockName)) {
        if (isClientSideActor(player)) {
#ifdef TACZ_CLIENT
            recordClientWorkbenchInteract();
#endif
            return true;
        }
        if (auto handler = serverStatueInteractHandler.load(std::memory_order_acquire)) {
            handler(player, pos, *this, handSlot);
            return true;
        }
    }
    if (model::blocks::isPegboardBlockName(blockName)) {
        ItemStack const& held = (handSlot == HandSlot::Offhand) ? player.getOffhandSlot() : player.getSelectedItem();
        if (shiftHeld || (!held.isNull() && model::blocks::isPegboardBlockName(held.getTypeName()))) {
            return origin(player, pos, face, handSlot, hit);
        }
        std::optional<int> slot;
        if (hit) {
            slot = resolveDisplaySlotFromHit(*this, pos, *hit);
        }
        if (!slot && activeUseItemOnHit.active && activeUseItemOnHit.at == pos) {
            slot = resolveDisplaySlotFromHit(*this, pos, activeUseItemOnHit.hit);
        }
        if (!slot) {
            slot = computeAimedDisplaySlot(player, pos, *this);
        }
        bool const pegOccupied =
            slot.has_value() && isDisplaySlotOccupied(player.getDimensionBlockSource(), pos, *this, *slot);
        if (slot.has_value() && (pegOccupied || (!held.isNull() && canPlaceItemOnDisplay(held)))) {
            if (isClientSideActor(player)) {
#ifdef TACZ_CLIENT
                recordClientWorkbenchInteract();
#endif
                return true;
            }
            if (auto handler = serverPegboardUseHandler.load(std::memory_order_acquire)) {
                handler(player, pos, *this, slot, handSlot);
                return true;
            }
        }
        return origin(player, pos, face, handSlot, hit);
    }
    if (model::blocks::isDisplayCaseBlockName(blockName)) {
        ItemStack const& held = (handSlot == HandSlot::Offhand) ? player.getOffhandSlot() : player.getSelectedItem();
        if (shiftHeld && (held.isNull() || !held.mBlock)) {
            if (nbt::readGun(player.getSelectedItem())) {
                return origin(player, pos, face, handSlot, hit);
            }
            if (isClientSideActor(player)) {
#ifdef TACZ_CLIENT
                recordClientWorkbenchInteract();
#endif
                return true;
            }
            if (auto handler = serverDisplayCaseUseHandler.load(std::memory_order_acquire)) {
                handler(player, pos, *this, std::nullopt, handSlot);
                return true;
            }
            return origin(player, pos, face, handSlot, hit);
        }
        if (shiftHeld) {
            return origin(player, pos, face, handSlot, hit);
        }
        auto const st = readDisplayCaseState(*this);
        if (st.locked) {
            if (held.isNull() || nbt::readGun(held)) {
                if (isClientSideActor(player)) {
#ifdef TACZ_CLIENT
                    recordClientWorkbenchInteract();
#endif
                    return true;
                }
                player.stopUsingItem();
                return true;
            }
            return origin(player, pos, face, handSlot, hit);
        }
        std::optional<int> slot;
        if (hit) {
            slot = resolveDisplaySlotFromHit(*this, pos, *hit);
        }
        if (!slot && activeUseItemOnHit.active && activeUseItemOnHit.at == pos) {
            slot = resolveDisplaySlotFromHit(*this, pos, activeUseItemOnHit.hit);
        }
        if (!slot) {
            slot = computeAimedDisplaySlot(player, pos, *this);
        }
        bool const occupied =
            slot.has_value() && isDisplaySlotOccupied(player.getDimensionBlockSource(), pos, *this, *slot);
        if (slot.has_value() && (occupied || (!held.isNull() && canPlaceItemOnDisplay(held)))) {
            if (isClientSideActor(player)) {
#ifdef TACZ_CLIENT
                recordClientWorkbenchInteract();
#endif
                return true;
            }
            if (auto handler = serverDisplayCaseUseHandler.load(std::memory_order_acquire)) {
                handler(player, pos, *this, slot, handSlot);
                return true;
            }
        }
        if (held.isNull()) {
            return true;
        }
        return origin(player, pos, face, handSlot, hit);
    }
    if (model::blocks::isAmmoStorageBlockName(blockName)) {
        if (isClientSideActor(player)) {
#ifdef TACZ_CLIENT
            recordClientWorkbenchInteract();
#endif
            return true;
        }
        if (auto handler = serverAmmoStorageUseHandler.load(std::memory_order_acquire)) {
            handler(player, pos, *this, handSlot);
            return true;
        }
    }
    return origin(player, pos, face, handSlot, hit);
}

LL_TYPE_INSTANCE_HOOK(
    WorkbenchBlockClipHook,
    ll::memory::HookPriority::Normal,
    Block,
    static_cast<BlockClipWithShapeFn>(&Block::clip),
    HitResult,
    BlockSource const&                             region,
    BlockPos const&                                pos,
    Vec3 const&                                    A,
    Vec3 const&                                    B,
    ShapeType                                      shapeType,
    optional_ref<GetCollisionShapeInterface const> entity
) {
    if (shapeType != ShapeType::Outline && shapeType != ShapeType::Collision
        && shapeType != ShapeType::CollisionForCamera) {
        return origin(region, pos, A, B, shapeType, entity);
    }
    namespace mb = model::blocks;
    std::string const& name = this->getTypeName();
    std::vector<mb::Box3> boxes;
    if (mb::isTargetBlockName(name)) {
        auto const st = readTargetState(*this);
        boxes         = mb::targetShapeBoxes(st.cardinal, st.part, st.stand);
    } else if (mb::isPegboardBlockName(name)) {
        auto const st = readPegboardState(*this);
        boxes         = mb::pegboardShapeBoxes(st.cardinal, st.shape);
    } else if (mb::isDisplayCaseBlockName(name)) {
        auto const st = readDisplayCaseState(*this);
        boxes         = mb::displayCaseShapeBoxes(st.cardinal, st.locked, shapeType == ShapeType::Outline);
    } else {
        return origin(region, pos, A, B, shapeType, entity);
    }

    glm::dvec3 const localFrom{
        static_cast<double>(A.x) - static_cast<double>(pos.x),
        static_cast<double>(A.y) - static_cast<double>(pos.y),
        static_cast<double>(A.z) - static_cast<double>(pos.z),
    };
    glm::dvec3 const localTo{
        static_cast<double>(B.x) - static_cast<double>(pos.x),
        static_cast<double>(B.y) - static_cast<double>(pos.y),
        static_cast<double>(B.z) - static_cast<double>(pos.z),
    };
    auto const hit = mb::rayClipBoxes(boxes, localFrom, localTo);

    HitResult out{};
    out.mStartPos     = A;
    Vec3 const delta{B.x - A.x, B.y - A.y, B.z - A.z};
    float const len   = delta.length();
    out.mRayDir       = len > 1e-6f ? Vec3{delta.x / len, delta.y / len, delta.z / len} : Vec3{0.0f, 0.0f, 0.0f};
    out.mIsHitLiquid  = false;
    out.mLiquidFacing = 0;
    out.mIndirectHit  = false;
    if (!hit.hit) {
        out.mType = HitResultType::NoHit;
        return out;
    }
    out.mType   = HitResultType::Tile;
    out.mFacing = hit.face;
    out.mBlock  = pos;
    out.mPos    = Vec3{
        static_cast<float>(static_cast<double>(pos.x) + hit.localPos.x),
        static_cast<float>(static_cast<double>(pos.y) + hit.localPos.y),
        static_cast<float>(static_cast<double>(pos.z) + hit.localPos.z),
    };
    return out;
}

LL_TYPE_INSTANCE_HOOK(
    WorkbenchGetPlacementBlockHook,
    ll::memory::HookPriority::Normal,
    BlockType,
    &BlockType::$getPlacementBlock,
    Block const&,
    Actor const&    by,
    BlockPos const& pos,
    uchar           face,
    Vec3 const&     clickPos,
    int             itemValue
) {
    namespace mb               = model::blocks;
    std::string const& typeName = this->getTypeName();
    bool const         isCase   = mb::isDisplayCaseBlockName(typeName);
    bool const         isPeg    = mb::isPegboardBlockName(typeName);
    if (!isCase && !isPeg) {
        return origin(by, pos, face, clickPos, itemValue);
    }

    BlockSource&   region     = const_cast<Actor&>(by).getDimensionBlockSource();
    BlockPos const off        = oppositeFaceOffset(face);
    BlockPos const clickedPos{pos.x + off.x, pos.y + off.y, pos.z + off.z};

    if (isCase) {
        bool const clickedIsCase =
            isWithinHeightAndLoaded(region, clickedPos) && mb::isDisplayCaseBlockName(region.getBlock(clickedPos).getTypeName());
        std::string facing;
        if (clickedIsCase) {
            facing = readDisplayCaseState(region.getBlock(clickedPos)).cardinal;
        } else if (face == 0 || face == 1) {
            facing = std::string(gun::workbench::cardinalFromYaw(by.getRotation().y));
        } else {
            facing = std::string(facingFaceToCardinal(face));
        }

        DisplayCaseBlockState target;
        target.cardinal = facing;
        target.locked   = true;
        if (!isShiftInputHeld(by)) {
            std::set<BlockPos, BlockPosLess>        forceConnected;
            std::set<BlockPos, BlockPosLess> const* forcePtr = nullptr;
            if (clickedIsCase) {
                forceConnected = collectConnectedDisplayCases(region, clickedPos, facing);
                forcePtr       = &forceConnected;
            }
            target.left =
                shouldAutoConnectDisplayCase(region, pos, facing, mb::counterClockwiseCardinal(facing), forcePtr);
            target.right =
                shouldAutoConnectDisplayCase(region, pos, facing, mb::clockwiseCardinal(facing), forcePtr);
            target.up   = shouldAutoConnectDisplayCase(region, pos, facing, "up", forcePtr);
            target.down = shouldAutoConnectDisplayCase(region, pos, facing, "down", forcePtr);
        }
        if (Block const* perm = findDisplayCasePerm(*this, target)) {
            return *perm;
        }
        return origin(by, pos, face, clickPos, itemValue);
    }

    // tacz:gun_pegboard or tacz:glow_gun_pegboard
    std::string_view const playerOppFacing = gun::workbench::cardinalFromYaw(by.getRotation().y);
    std::string_view const faceCardinal    = facingFaceToCardinal(face);
    bool const             clickedIsPeg =
        isWithinHeightAndLoaded(region, clickedPos) && mb::isPegboardBlockName(region.getBlock(clickedPos).getTypeName());

    std::string             clickedCardinalStorage;
    mb::PegboardShape       clickedShape = mb::PegboardShape::Straight;
    if (clickedIsPeg) {
        auto const targetSt    = readPegboardState(region.getBlock(clickedPos));
        clickedCardinalStorage = targetSt.cardinal;
        clickedShape           = targetSt.shape;
    }
    std::string_view const placedFacing = mb::computePegboardPlacementFacing(
        playerOppFacing,
        faceCardinal,
        face,
        clickedIsPeg,
        clickedCardinalStorage,
        clickedShape
    );

    auto const       shape = computePegboardConnectedShape(region, pos, placedFacing);
    std::optional<int> predictedColor;
    ItemStack const& held = by.isPlayer() ? static_cast<Player const&>(by).getSelectedItem() : ItemStack::EMPTY_ITEM();
    if (!held.isNull() && held.mUserData && held.mUserData->contains(PegboardColorNbtKey, Tag::Int)) {
        predictedColor = static_cast<int>((*held.mUserData)[PegboardColorNbtKey]) & 0xFFFFFF;
    } else if (!isShiftInputHeld(by) && clickedIsPeg && isWithinHeightAndLoaded(region, clickedPos)) {
        if (auto const* actor = region.getBlockEntity(clickedPos); actor && actor->getType() == BlockActorType::DecoratedPot) {
            auto const& pot = static_cast<DecoratedPotBlockActor const&>(*actor);
            if (auto encoded = mb::unpackSherdSlots(*pot.mSherdItemNames, mb::PegboardDataPrefix)) {
                if (auto data = mb::decodePegboardData(*encoded); data && data->color.has_value()) {
                    predictedColor = *data->color & 0xFFFFFF;
                }
            }
        }
    }
    bool const dyed = predictedColor.has_value();
    if (isClientSideActor(by)) {
        if (predictedColor) {
            registerPredictedPegboardColor(pos, *predictedColor);
        } else {
            clearPredictedPegboardColor(pos);
        }
    }
    if (Block const* perm = findPegboardPerm(*this, placedFacing, dyed, shape)) {
        return *perm;
    }
    return origin(by, pos, face, clickPos, itemValue);
}

std::mutex                            clientSlotRemoveMutex;
BlockPos                              lastClientSlotRemovePos{};
std::chrono::steady_clock::time_point lastClientSlotRemoveAt{};

bool tryHandleSlotStartDestroy(Player& player, BlockPos const& pos, bool& hasDestroyedBlock) {
    if (nbt::readGun(player.getSelectedItem())) return false;
    auto& region = player.getDimensionBlockSource();
    if (pos.y < region.getMinHeight() || pos.y >= region.getMaxHeight() || !region.hasChunksAt(pos, 0, false)) {
        return false;
    }
    auto const&        block = region.getBlock(pos);
    std::string const& name  = block.getTypeName();
    bool const         isPeg = model::blocks::isPegboardBlockName(name);
    bool const         isCase =
        model::blocks::isDisplayCaseBlockName(name) && !readDisplayCaseState(block).locked;
    if (!isPeg && !isCase) return false;

    std::optional<int> slot;
    if (isClientSideActor(player)) {
        auto const& hr = player.getLevel().getHitResult();
        if (hr.mType == HitResultType::Tile && hr.mBlock == pos) {
            slot = resolveDisplaySlotFromHit(block, pos, hr.mPos);
        }
    }
    if (!slot) {
        slot = computeAimedDisplaySlot(player, pos, block);
    }
    bool const occupied = slot.has_value() && isDisplaySlotOccupied(region, pos, block, *slot);

    if (isClientSideActor(player)) {
        auto const now = std::chrono::steady_clock::now();
        std::lock_guard lock(clientSlotRemoveMutex);
        if (occupied) {
            hasDestroyedBlock = false;
            if (pos == lastClientSlotRemovePos && now - lastClientSlotRemoveAt < std::chrono::milliseconds(200)) {
                return true;
            }
            lastClientSlotRemovePos = pos;
            lastClientSlotRemoveAt  = now;
            net::DisplaySlotRemovePacket{pos.x, pos.y, pos.z, *slot, isShiftInputHeld(player)}.sendToServer();
            return true;
        }
        if (pos == lastClientSlotRemovePos && now - lastClientSlotRemoveAt < std::chrono::milliseconds(250)) {
            hasDestroyedBlock = false;
            return true;
        }
        return false;
    }

    if (!occupied) return false;

    hasDestroyedBlock = false;
    if (isPeg) {
        if (auto fn = serverPegboardDestroyHandler.load(std::memory_order_acquire)) {
            fn(player, pos, block, *slot);
        }
    } else {
        if (auto fn = serverDisplayCaseDestroyHandler.load(std::memory_order_acquire)) {
            fn(player, pos, block, *slot);
        }
    }
    return true;
}

LL_TYPE_INSTANCE_HOOK(
    WorkbenchStartDestroyBlockHook,
    ll::memory::HookPriority::Normal,
    GameMode,
    &GameMode::$startDestroyBlock,
    bool,
    BlockPos const& pos,
    uchar           face,
    bool&           hasDestroyedBlock
) {
    if (nbt::readGun(this->mPlayer.getSelectedItem())) {
        hasDestroyedBlock = false;
        return false;
    }
    if (tryHandleSlotStartDestroy(this->mPlayer, pos, hasDestroyedBlock)) {
        return false;
    }
    return origin(pos, face, hasDestroyedBlock);
}

LL_TYPE_INSTANCE_HOOK(
    WorkbenchSurvivalStartDestroyBlockHook,
    ll::memory::HookPriority::Normal,
    SurvivalMode,
    &SurvivalMode::$startDestroyBlock,
    bool,
    BlockPos const& pos,
    uchar           face,
    bool&           hasDestroyedBlock
) {
    if (nbt::readGun(this->mPlayer.getSelectedItem())) {
        hasDestroyedBlock = false;
        return false;
    }
    if (tryHandleSlotStartDestroy(this->mPlayer, pos, hasDestroyedBlock)) {
        return false;
    }
    return origin(pos, face, hasDestroyedBlock);
}

bool isBlockedContainerItem(ItemStackBase const& item) {
    return !item.isNull() && model::blocks::isAmmoStorageBlockName(item.getTypeName());
}

LL_TYPE_INSTANCE_HOOK(
    ShulkerBoxAllowedInSlotHook,
    ll::memory::HookPriority::Normal,
    ShulkerBoxContainerValidation,
    &ShulkerBoxContainerValidation::$isItemAllowedInSlot,
    bool,
    ContainerScreenContext const& ctx,
    int const                     slot,
    ItemStackBase const&          item,
    int const                     amount,
    bool                          flag
) {
    if (isBlockedContainerItem(item)) return false;
    return origin(ctx, slot, item, amount, flag);
}

LL_TYPE_INSTANCE_HOOK(
    ShulkerBoxCanPushInItemHook,
    ll::memory::HookPriority::Normal,
    ShulkerBoxBlockActor,
    &ShulkerBoxBlockActor::$canPushInItem,
    bool,
    int              slot,
    int              face,
    ItemStack const& item
) {
    if (isBlockedContainerItem(item)) return false;
    return origin(slot, face, item);
}

LL_TYPE_INSTANCE_HOOK(
    DynamicContainerAllowedInSlotHook,
    ll::memory::HookPriority::Normal,
    DynamicContainerValidation,
    &DynamicContainerValidation::$isItemAllowedInSlot,
    bool,
    ContainerScreenContext const& screenContext,
    int const                     slot,
    ItemStackBase const&          item,
    int const                     amount,
    bool                          isInternalTransfer
) {
    if (isBlockedContainerItem(item)) return false;
    return origin(screenContext, slot, item, amount, isInternalTransfer);
}

std::optional<BlockPos> comparatorBehindOffset(int dir) {
    switch (dir) {
    case 2:
        return BlockPos{0, 0, 1};
    case 3:
        return BlockPos{0, 0, -1};
    case 4:
        return BlockPos{1, 0, 0};
    case 5:
        return BlockPos{-1, 0, 0};
    default:
        return std::nullopt;
    }
}

LL_TYPE_INSTANCE_HOOK(
    AmmoStorageCircuitEvaluateHook,
    ll::memory::HookPriority::Normal,
    CircuitSystem,
    &CircuitSystem::evaluate,
    void,
    BlockSource* region
) {
    if (region && !region->getLevel().isClientSide()) {
        if (auto fn = serverAmmoStorageComparatorHandler.load(std::memory_order_acquire)) {
            auto inLoadedRegion = [region](BlockPos const& p) -> bool {
                return p.y >= region->getMinHeight() && p.y < region->getMaxHeight()
                    && region->hasChunksAt(p, 0, false);
            };
            auto processComponent = [&](BlockPos const& compPos, BaseCircuitComponent* base) {
                if (!base || base->mRemoved) return;
                if (base->getCircuitComponentType() != CircuitComponentType::ComparatorCapacitor) return;
                auto*      cmp = static_cast<ComparatorCapacitor*>(base);
                auto const off = comparatorBehindOffset(cmp->getDirection());
                if (!off) return;

                BlockPos const rear1{compPos.x + off->x, compPos.y + off->y, compPos.z + off->z};
                if (!inLoadedRegion(rear1)) return;
                Block const&       b1 = region->getBlock(rear1);
                std::optional<int> sig;
                if (model::blocks::isAmmoStorageBlockName(b1.getTypeName())) {
                    sig = fn(*region, rear1, b1);
                } else if (b1.mDirectData->mIsOpaqueFullBlock && cmp->mRearStrength < 15) {
                    BlockPos const rear2{rear1.x + off->x, rear1.y + off->y, rear1.z + off->z};
                    if (inLoadedRegion(rear2)) {
                        Block const& b2 = region->getBlock(rear2);
                        if (model::blocks::isAmmoStorageBlockName(b2.getTypeName())) {
                            sig = fn(*region, rear2, b2);
                        }
                    }
                }

                std::tuple<void const*, int, int, int> const key{
                    static_cast<void const*>(this), compPos.x, compPos.y, compPos.z
                };
                std::lock_guard lock(drivenComparatorsMutex);
                if (sig.has_value()) {
                    cmp->mRearAnalogStrength = std::clamp(*sig, 0, 15);
                    cmp->mHasAnalogBeenSet   = true;
                    drivenComparators.insert(key);
                } else if (drivenComparators.erase(key) > 0) {
                    cmp->mRearAnalogStrength = -1;
                }
            };
            try {
                for (auto& [pos, compPtr] : this->mSceneGraph->mAllComponents) {
                    processComponent(pos, compPtr.get());
                }
                for (auto& [pos, entry] : this->mSceneGraph->mPendingAdds) {
                    BaseCircuitComponent* raw =
                        entry.mComponent.get() ? entry.mComponent.get() : static_cast<BaseCircuitComponent*>(entry.mRawComponentPtr);
                    processComponent(pos, raw);
                }
            } catch (...) {
            }
        }
    }
    origin(region);
}

LL_TYPE_INSTANCE_HOOK(
    WorkbenchBaseUseItemHook,
    ll::memory::HookPriority::Normal,
    GameMode,
    &GameMode::baseUseItem,
    bool,
    ItemStack const& item,
    HandSlot         handSlot
) {
    Player& player = this->mPlayer;
    if (shouldSuppressUseItem(player)) {
        player.stopUsingItem();
        static std::atomic<int> traceCount{0};
        if (traceCount.fetch_add(1) < 6) {
            logger().info(
                "[wb-interact] suppressed baseUseItem client={} item={}",
                isClientSideActor(player),
                item.isNull() ? "<null>" : item.getTypeName()
            );
        }
        return false;
    }
    return origin(item, handSlot);
}

#ifdef TACZ_CLIENT
LL_TYPE_INSTANCE_HOOK(
    WorkbenchClientUseItemHook,
    ll::memory::HookPriority::Normal,
    GameMode,
    &GameMode::$useItem,
    bool,
    ItemStack& item,
    HandSlot   handSlot
) {
    Player& player = this->mPlayer;
    if (isClientSideActor(player) && shouldSuppressClientUseItem()) {
        player.stopUsingItem();
        return false;
    }
    return origin(item, handSlot);
}

LL_TYPE_INSTANCE_HOOK(
    WorkbenchSurvivalUseItemHook,
    ll::memory::HookPriority::Normal,
    SurvivalMode,
    &SurvivalMode::$useItem,
    bool,
    ItemStack&     item,
    HandSlot const handSlot
) {
    Player& player = this->mPlayer;
    if (isClientSideActor(player) && shouldSuppressClientUseItem()) {
        player.stopUsingItem();
        return false;
    }
    return origin(item, handSlot);
}

LL_TYPE_INSTANCE_HOOK(
    WorkbenchClientUseItemOnHook,
    ll::memory::HookPriority::Normal,
    GameMode,
    &GameMode::$useItemOn,
    InteractionResult,
    ItemStack&      item,
    BlockPos const& at,
    uchar           face,
    Vec3 const&     hit,
    HandSlot        handSlot,
    Block const*    targetBlock,
    bool            isFirstEvent
) {
    struct UseItemOnHitScope {
        ActiveUseItemOnHit prev;
        explicit UseItemOnHitScope(BlockPos const& p, Vec3 const& h) : prev(activeUseItemOnHit) {
            activeUseItemOnHit = {true, p, h};
        }
        ~UseItemOnHitScope() { activeUseItemOnHit = prev; }
    } const useItemOnHitScope{at, hit};

    struct ScopeReset {
        bool& active;
        ~ScopeReset() { active = false; }
    } const reset{activeClientPlace.active};
    activeClientPlace.active = false;

    Player& player = this->mPlayer;
    if (isClientSideActor(player)) {
        auto&       region  = player.getDimensionBlockSource();
        auto const& clicked = targetBlock ? *targetBlock : region.getBlock(at);
        std::string const& clickedName = clicked.getTypeName();
        bool const         shiftHeld   = isShiftInputHeld(player);
        bool const         isInteractiveBench =
            !shiftHeld
            && (gun::workbench::isWorkbenchBlockName(clickedName) || model::blocks::isStatueBlockName(clickedName));
        bool isInteractivePegboard = false;
        if (!shiftHeld && model::blocks::isPegboardBlockName(clickedName)
            && (item.isNull() || !model::blocks::isPegboardBlockName(item.getTypeName()))) {
            std::optional<int> slot = resolveDisplaySlotFromHit(clicked, at, hit);
            if (!slot) {
                slot = computeAimedDisplaySlot(player, at, clicked);
            }
            bool const occupied = slot.has_value() && isDisplaySlotOccupied(region, at, clicked, *slot);
            isInteractivePegboard = slot.has_value() && (occupied || (!item.isNull() && canPlaceItemOnDisplay(item)));
        }
        bool isInteractiveDisplayCase = false;
        if (model::blocks::isDisplayCaseBlockName(clickedName)) {
            auto const st = readDisplayCaseState(clicked);
            if (shiftHeld) {
                isInteractiveDisplayCase =
                    !nbt::readGun(player.getSelectedItem()) && (item.isNull() || !item.mBlock);
            } else if (st.locked) {
                isInteractiveDisplayCase = item.isNull() || nbt::readGun(item).has_value();
            } else {
                std::optional<int> slot = resolveDisplaySlotFromHit(clicked, at, hit);
                if (!slot) {
                    slot = computeAimedDisplaySlot(player, at, clicked);
                }
                bool const occupied = slot.has_value() && isDisplaySlotOccupied(region, at, clicked, *slot);
                isInteractiveDisplayCase =
                    item.isNull() || occupied || (slot.has_value() && canPlaceItemOnDisplay(item));
            }
        }
        bool const isInteractiveAmmoStorage =
            model::blocks::isAmmoStorageBlockName(clickedName)
            && (!shiftHeld
                || (!item.isNull()
                    && (item.getTypeName() == "tacz:ammo_box" || item.getTypeName() == "minecraft:gold_ingot"
                        || item.getTypeName() == "minecraft:diamond")));

        bool isTargetMinecartPlace = false;
        if (!item.isNull() && item.getTypeName() == "tacz:target_minecart" && clicked.getBlockType().isRailBlock()) {
            AABB const railBox{
                Vec3{static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z)},
                Vec3{static_cast<float>(at.x + 1), static_cast<float>(at.y + 1), static_cast<float>(at.z + 1)},
            };
            bool occupied = false;
            for (Actor* existing : region.fetchEntities(nullptr, railBox, false, false)) {
                if (existing && !existing->mRemoved && !existing->hasCategory(ActorCategory::Item)) {
                    occupied = true;
                    break;
                }
            }
            if (occupied) {
                recordClientWorkbenchInteract();
                this->mBuildContext->mLastBuildBlockWasInteractive   = true;
                this->mBuildContext->mLastBuildBlockHadSuccessfulUse = true;
                return InteractionResult{true, false};
            }
            isTargetMinecartPlace = true;
        }

        if (isInteractiveBench || isInteractivePegboard || isInteractiveDisplayCase || isInteractiveAmmoStorage
            || isTargetMinecartPlace) {
            recordClientWorkbenchInteract();
            this->mBuildContext->mLastBuildBlockWasInteractive   = true;
            this->mBuildContext->mLastBuildBlockHadSuccessfulUse = true;
            if (!isFirstEvent || client::modal::isOpen()) {
                return InteractionResult{true, false};
            }
            InteractionResult res = origin(item, at, face, hit, handSlot, targetBlock, isFirstEvent);
            this->mBuildContext->mLastBuildBlockWasInteractive   = true;
            this->mBuildContext->mLastBuildBlockHadSuccessfulUse = true;
            if (isTargetMinecartPlace) {
                return InteractionResult{true, true};
            }
            return res;
        }
        if (!item.isNull() && model::blocks::isTaczDecorationBlockName(item.getTypeName())) {
            bool const replaces = clicked.isAir()
                               || clicked.getMaterial().mLiquid
                               || clicked.getBlockType().canBeBuiltOver(clicked, region, at);
            auto const foot = gun::workbench::workbenchFootPos(at.x, at.y, at.z, face, replaces);
            BlockPos const footPos{foot.x, foot.y, foot.z};
            BlockPos const upperPos{footPos.x, footPos.y + 1, footPos.z};
            auto canReplace = [&](BlockPos const& p) {
                if (p.y < region.getMinHeight() || p.y >= region.getMaxHeight()) return false;
                auto const& b = region.getBlock(p);
                return b.isAir() || b.getMaterial().mLiquid || b.getBlockType().canBeBuiltOver(b, region, p);
            };
            bool const clickedStatue = model::blocks::isStatueBlockName(clickedName);
            if ((clickedStatue && !shiftHeld) || !canReplace(footPos) || !canReplace(upperPos)) {
                return InteractionResult{false, false};
            }
        }
        if (!item.isNull() && gun::workbench::isWorkbenchBlockName(item.getTypeName())) {
            if (auto packId = nbt::resolvedBlockId(item)) {
                bool const replaces = clicked.isAir()
                                   || clicked.getMaterial().mLiquid
                                   || clicked.getBlockType().canBeBuiltOver(clicked, region, at);
                auto const     foot = gun::workbench::workbenchFootPos(at.x, at.y, at.z, face, replaces);
                BlockPos const footPos{foot.x, foot.y, foot.z};
                registerPendingWorkbenchActorPackId(footPos, item.getTypeName(), *packId);
                activeClientPlace.blockName = item.getTypeName();
                activeClientPlace.packId    = *packId;
                activeClientPlace.active    = true;
                static std::atomic<int> traceCount{0};
                if (traceCount.fetch_add(1) < 4) {
                    logger().info(
                        "[wb-render] client useItemOn item={} pack={} at=({},{},{}) face={} replaces={} foot=({},{},{})",
                        item.getTypeName(),
                        packId->toString(),
                        at.x,
                        at.y,
                        at.z,
                        static_cast<int>(face),
                        replaces,
                        footPos.x,
                        footPos.y,
                        footPos.z
                    );
                }
            }
        }
    }
    return origin(item, at, face, hit, handSlot, targetBlock, isFirstEvent);
}
#endif

void installHooks() {
    if (!loadResourcesHooked) loadResourcesHooked = LoadWorkbenchBlockDefHook::hook() == 0;
    if (!digestServerBlocksHooked) digestServerBlocksHooked = DigestWorkbenchServerBlocksHook::hook() == 0;
    if (!cacheBlockDataHooked) cacheBlockDataHooked = CacheWorkbenchBlockDataHook::hook() == 0;
    if (!createBlockActorHooked) createBlockActorHooked = CreateWorkbenchBlockActorHook::hook() == 0;
    if (!loadStaticBlockActorHooked) loadStaticBlockActorHooked = LoadWorkbenchBlockActorHook::hook() == 0;
    if (!asItemInstanceHooked) asItemInstanceHooked = WorkbenchAsItemInstanceHook::hook() == 0;
    if (!workbenchUseHooked) workbenchUseHooked = WorkbenchBlockUseHook::hook() == 0;
    if (!baseUseItemHooked) baseUseItemHooked = WorkbenchBaseUseItemHook::hook() == 0;
    if (!blockClipHooked) blockClipHooked = WorkbenchBlockClipHook::hook() == 0;
    if (!getPlacementBlockHooked) getPlacementBlockHooked = WorkbenchGetPlacementBlockHook::hook() == 0;
    if (!startDestroyBlockHooked) startDestroyBlockHooked = WorkbenchStartDestroyBlockHook::hook() == 0;
    if (!survivalStartDestroyHooked) {
        survivalStartDestroyHooked = WorkbenchSurvivalStartDestroyBlockHook::hook() == 0;
    }
    if (!circuitEvaluateHooked) {
        circuitEvaluateHooked = AmmoStorageCircuitEvaluateHook::hook() == 0;
    }
    if (!shulkerAllowedInSlotHooked) {
        shulkerAllowedInSlotHooked = ShulkerBoxAllowedInSlotHook::hook() == 0;
    }
    if (!shulkerCanPushInItemHooked) {
        shulkerCanPushInItemHooked = ShulkerBoxCanPushInItemHook::hook() == 0;
    }
    if (!dynamicAllowedInSlotHooked) {
        dynamicAllowedInSlotHooked = DynamicContainerAllowedInSlotHook::hook() == 0;
    }
#ifdef TACZ_CLIENT
    if (!initBlockGraphicsHooked) initBlockGraphicsHooked = InitWorkbenchBlockGraphicsHook::hook() == 0;
    if (!reloadBlockTexturesHooked) reloadBlockTexturesHooked = ReloadWorkbenchBlockTexturesHook::hook() == 0;
    if (!useItemHooked) useItemHooked = WorkbenchClientUseItemHook::hook() == 0;
    if (!survivalUseItemHooked) survivalUseItemHooked = WorkbenchSurvivalUseItemHook::hook() == 0;
    if (!useItemOnHooked) useItemOnHooked = WorkbenchClientUseItemOnHook::hook() == 0;
#endif
}

} // namespace

void load() {
    installHooks();
    crafting::load();
    logger().info(
        "[wb-block] load hooks loadResources={} digestServer={} cacheData={} blockUse={} baseUseItem={} clip={} getPlacementBlock={} startDestroy={} survivalStartDestroy={} circuitEval={}",
        loadResourcesHooked,
        digestServerBlocksHooked,
        cacheBlockDataHooked,
        workbenchUseHooked,
        baseUseItemHooked,
        blockClipHooked,
        getPlacementBlockHooked,
        startDestroyBlockHooked,
        survivalStartDestroyHooked,
        circuitEvaluateHooked
    );
#ifdef TACZ_CLIENT
    logger().info(
        "[wb-render] load hooks initBlockGraphics={} reloadBlockTextures={} blockUse={} useItem={} survivalUseItem={} useItemOn={}",
        initBlockGraphicsHooked,
        reloadBlockTexturesHooked,
        workbenchUseHooked,
        useItemHooked,
        survivalUseItemHooked,
        useItemOnHooked
    );
#endif
    logger().info(
        "[wb-actor] load hooks createBlockActor={} loadStatic={} asItemInstance={}",
        createBlockActorHooked,
        loadStaticBlockActorHooked,
        asItemInstanceHooked
    );
}

void enable() {
    installHooks();
    crafting::enable();
}

void setServerInteractHandler(ServerInteractHandler handler) {
    serverInteractHandler.store(handler, std::memory_order_release);
}

void setServerStatueInteractHandler(ServerStatueInteractHandler handler) {
    serverStatueInteractHandler.store(handler, std::memory_order_release);
}

void setServerSuppressUseItemChecker(ServerSuppressUseItemChecker checker) {
    serverSuppressUseItemChecker.store(checker, std::memory_order_release);
}

void setServerPegboardHandlers(ServerSlotUseHandler useFn, ServerSlotDestroyHandler destroyFn) {
    serverPegboardUseHandler.store(useFn, std::memory_order_release);
    serverPegboardDestroyHandler.store(destroyFn, std::memory_order_release);
}

void setServerDisplayCaseHandlers(ServerSlotUseHandler useFn, ServerSlotDestroyHandler destroyFn) {
    serverDisplayCaseUseHandler.store(useFn, std::memory_order_release);
    serverDisplayCaseDestroyHandler.store(destroyFn, std::memory_order_release);
}

void setServerAmmoStorageHandlers(ServerAmmoStorageUseHandler useFn, ServerAmmoStorageComparatorHandler compFn) {
    serverAmmoStorageUseHandler.store(useFn, std::memory_order_release);
    serverAmmoStorageComparatorHandler.store(compFn, std::memory_order_release);
}

void setServerTargetActorLoadHandler(ServerTargetActorLoadHandler loadFn) {
    serverTargetActorLoadHandler.store(loadFn, std::memory_order_release);
}

bool isShiftInputHeld(Actor const& actor) {
    if (actor.isSneaking()) return true;
    bool const  flying = actor.isPlayer() && static_cast<Player const&>(actor).isFlying();
    auto const& ctx    = actor.getEntityContext();
    if (auto move = ctx.tryGetComponent<MoveInputComponent>()) {
        auto checkState = [&](MoveInputState const& st) {
            auto const& f = *st.mFlagValues;
            if (f.test(static_cast<size_t>(MoveInputState::Flag::SneakInputCurrentlyDown))
                || f.test(static_cast<size_t>(MoveInputState::Flag::SneakDown))
                || f.test(static_cast<size_t>(MoveInputState::Flag::SneakToggleDown))) {
                return true;
            }
            if (flying && f.test(static_cast<size_t>(MoveInputState::Flag::Descend))) {
                return true;
            }
            return false;
        };
        if (checkState(*move->mRawInputState) || checkState(*move->mInputState)) {
            return true;
        }
        auto const& mf = *move->mFlagValues;
        if (mf.test(static_cast<size_t>(MoveInputComponent::Flag::Sneaking))
            || mf.test(static_cast<size_t>(MoveInputComponent::Flag::PersistSneak))
            || (flying && mf.test(static_cast<size_t>(MoveInputComponent::Flag::WantDown)))) {
            return true;
        }
    }
#ifdef TACZ_CLIENT
    if (auto raw = ctx.tryGetComponent<RawMoveInputComponent>()) {
        auto const& f = *raw->mRawInput->mFlagValues;
        if (f.test(static_cast<size_t>(MoveInputState::Flag::SneakInputCurrentlyDown))
            || f.test(static_cast<size_t>(MoveInputState::Flag::SneakDown))
            || f.test(static_cast<size_t>(MoveInputState::Flag::SneakToggleDown))
            || (flying && f.test(static_cast<size_t>(MoveInputState::Flag::Descend)))) {
            return true;
        }
    }
#endif
    if (!isClientSideActor(actor)) {
        if (auto srv = ctx.tryGetComponent<ServerPlayerCurrentMovementComponent>()) {
            auto const& in = *srv->mCurrentUpdate->mInputData;
            if (in.contains(PlayerAuthInputPacketPayload::InputData::SneakCurrentRaw)
                || in.contains(PlayerAuthInputPacketPayload::InputData::SneakDown)
                || in.contains(PlayerAuthInputPacketPayload::InputData::Sneaking)
                || in.contains(PlayerAuthInputPacketPayload::InputData::SneakToggleDown)
                || (flying
                    && (in.contains(PlayerAuthInputPacketPayload::InputData::Descend)
                        || in.contains(PlayerAuthInputPacketPayload::InputData::WantDown)))) {
                return true;
            }
        }
    }
    return false;
}

void disable() {
    crafting::disable();
    {
        std::lock_guard lock(clientSlotRemoveMutex);
        lastClientSlotRemovePos = {};
        lastClientSlotRemoveAt  = {};
    }
#ifdef TACZ_CLIENT
    if (useItemOnHooked) {
        WorkbenchClientUseItemOnHook::unhook();
        useItemOnHooked = false;
    }
    if (survivalUseItemHooked) {
        WorkbenchSurvivalUseItemHook::unhook();
        survivalUseItemHooked = false;
    }
    if (useItemHooked) {
        WorkbenchClientUseItemHook::unhook();
        useItemHooked = false;
    }
    if (reloadBlockTexturesHooked) {
        ReloadWorkbenchBlockTexturesHook::unhook();
        reloadBlockTexturesHooked = false;
    }
    if (initBlockGraphicsHooked) {
        InitWorkbenchBlockGraphicsHook::unhook();
        initBlockGraphicsHooked = false;
    }
    workbenchBlockGraphics.fill(nullptr);
    targetBlockGraphics       = nullptr;
    statueBlockGraphics       = nullptr;
    gunPegboardBlockGraphics  = nullptr;
    glowPegboardBlockGraphics = nullptr;
    displayCaseBlockGraphics  = nullptr;
    ammoStorageBlockGraphics.fill(nullptr);
    {
        std::lock_guard lock(clientInteractMutex);
        suppressClientUseItemUntil = {};
    }
#endif
    serverTargetActorLoadHandler.store(nullptr, std::memory_order_release);
    serverAmmoStorageComparatorHandler.store(nullptr, std::memory_order_release);
    serverAmmoStorageUseHandler.store(nullptr, std::memory_order_release);
    serverDisplayCaseDestroyHandler.store(nullptr, std::memory_order_release);
    serverDisplayCaseUseHandler.store(nullptr, std::memory_order_release);
    serverPegboardDestroyHandler.store(nullptr, std::memory_order_release);
    serverPegboardUseHandler.store(nullptr, std::memory_order_release);
    serverSuppressUseItemChecker.store(nullptr, std::memory_order_release);
    serverStatueInteractHandler.store(nullptr, std::memory_order_release);
    serverInteractHandler.store(nullptr, std::memory_order_release);
    if (dynamicAllowedInSlotHooked) {
        DynamicContainerAllowedInSlotHook::unhook();
        dynamicAllowedInSlotHooked = false;
    }
    if (shulkerCanPushInItemHooked) {
        ShulkerBoxCanPushInItemHook::unhook();
        shulkerCanPushInItemHooked = false;
    }
    if (shulkerAllowedInSlotHooked) {
        ShulkerBoxAllowedInSlotHook::unhook();
        shulkerAllowedInSlotHooked = false;
    }
    if (circuitEvaluateHooked) {
        AmmoStorageCircuitEvaluateHook::unhook();
        circuitEvaluateHooked = false;
    }
    {
        std::lock_guard lock(drivenComparatorsMutex);
        drivenComparators.clear();
    }
    if (survivalStartDestroyHooked) {
        WorkbenchSurvivalStartDestroyBlockHook::unhook();
        survivalStartDestroyHooked = false;
    }
    if (startDestroyBlockHooked) {
        WorkbenchStartDestroyBlockHook::unhook();
        startDestroyBlockHooked = false;
    }
    if (getPlacementBlockHooked) {
        WorkbenchGetPlacementBlockHook::unhook();
        getPlacementBlockHooked = false;
    }
    if (blockClipHooked) {
        WorkbenchBlockClipHook::unhook();
        blockClipHooked = false;
    }
    if (baseUseItemHooked) {
        WorkbenchBaseUseItemHook::unhook();
        baseUseItemHooked = false;
    }
    if (workbenchUseHooked) {
        WorkbenchBlockUseHook::unhook();
        workbenchUseHooked = false;
    }
    if (asItemInstanceHooked) {
        WorkbenchAsItemInstanceHook::unhook();
        asItemInstanceHooked = false;
    }
    if (loadStaticBlockActorHooked) {
        LoadWorkbenchBlockActorHook::unhook();
        loadStaticBlockActorHooked = false;
    }
    if (createBlockActorHooked) {
        CreateWorkbenchBlockActorHook::unhook();
        createBlockActorHooked = false;
    }
    if (cacheBlockDataHooked) {
        CacheWorkbenchBlockDataHook::unhook();
        cacheBlockDataHooked = false;
    }
    if (digestServerBlocksHooked) {
        DigestWorkbenchServerBlocksHook::unhook();
        digestServerBlocksHooked = false;
    }
    if (loadResourcesHooked) {
        LoadWorkbenchBlockDefHook::unhook();
        loadResourcesHooked = false;
    }
    {
        std::lock_guard lock(predictedPegboardMutex);
        predictedPegboardColors.clear();
    }
    std::lock_guard lock(pendingActorMutex);
    pendingActorPackIds.clear();
}

void applyPackIdToWorkbenchActor(BlockActor& actor, pack::ResourceId const& packId) {
    if (actor.getType() != BlockActorType::DecoratedPot) return;
    auto& pot     = static_cast<DecoratedPotBlockActor&>(actor);
    auto& vanilla = static_cast<VanillaBlockActor&>(actor);
    pot.mSherdItemNames->at(0) = std::string(WorkbenchSherdPrefix) + packId.toString();
    vanilla.setCustomName(Bedrock::Safety::RedactableString{packId.toString()});
    vanilla._setCustomNameSaved(true);
    vanilla._setCanRenderCustomName(false);
}

std::optional<pack::ResourceId> readPackIdFromWorkbenchActor(BlockActor const& actor) {
    if (actor.getType() != BlockActorType::DecoratedPot) return std::nullopt;
    auto const& pot     = static_cast<DecoratedPotBlockActor const&>(actor);
    auto const& vanilla = static_cast<VanillaBlockActor const&>(actor);
    auto const& sherd0  = pot.mSherdItemNames->at(0);
    if (sherd0.starts_with(WorkbenchSherdPrefix)) {
        if (auto parsed = pack::ResourceId::parse(std::string_view(sherd0).substr(WorkbenchSherdPrefix.size()))) {
            return parsed;
        }
    }
    if (vanilla.hasCustomName()) {
        if (auto parsed = pack::ResourceId::parse(vanilla.getCustomName().mUnredactedString)) {
            return parsed;
        }
    }
    return std::nullopt;
}

void registerPendingWorkbenchActorPackId(
    BlockPos const&         pos,
    std::string_view        blockName,
    pack::ResourceId const& packId
) {
    auto const now = std::chrono::steady_clock::now();
    std::lock_guard lock(pendingActorMutex);
    prunePendingPackIdsLocked(now);
    pendingActorPackIds[{pos.x, pos.y, pos.z}] = PendingActorPackId{std::string(blockName), packId, now};
}

std::optional<pack::ResourceId> lookupPendingWorkbenchActorPackId(BlockPos const& pos, std::string_view blockName) {
    auto const      now = std::chrono::steady_clock::now();
    std::lock_guard lock(pendingActorMutex);
    prunePendingPackIdsLocked(now);
    auto it = pendingActorPackIds.find({pos.x, pos.y, pos.z});
    if (it == pendingActorPackIds.end() || it->second.blockName != blockName) return std::nullopt;
    return it->second.packId;
}

void registerPredictedPegboardColor(BlockPos const& pos, int rgbColor) {
    auto const      now = std::chrono::steady_clock::now();
    std::lock_guard lock(predictedPegboardMutex);
    prunePredictedPegboardColorsLocked(now);
    predictedPegboardColors[{pos.x, pos.y, pos.z}] = PredictedPegboardColor{rgbColor & 0xFFFFFF, now};
}

std::optional<int> lookupPredictedPegboardColor(BlockPos const& pos) {
    auto const      now = std::chrono::steady_clock::now();
    std::lock_guard lock(predictedPegboardMutex);
    prunePredictedPegboardColorsLocked(now);
    auto it = predictedPegboardColors.find({pos.x, pos.y, pos.z});
    if (it == predictedPegboardColors.end()) return std::nullopt;
    return it->second.rgb;
}

void clearPredictedPegboardColor(BlockPos const& pos) {
    std::lock_guard lock(predictedPegboardMutex);
    predictedPegboardColors.erase({pos.x, pos.y, pos.z});
}

} // namespace tacz::block::workbench
