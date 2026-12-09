#include "server/ServerProbe.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <fmt/format.h>

#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/command/ServerCommandRegisterEvent.h"
#include "ll/api/io/Logger.h"
#include "ll/api/network/packet/Packet.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/thread/ServerThreadExecutor.h"

#include "mc/deps/core/string/HashedString.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/FloatTag.h"
#include "mc/deps/nbt/IntTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/server/commands/CommandOutputParameter.h"
#include "mc/server/commands/CommandPermissionLevel.h"
#include "mc/server/commands/CommandPosition.h"
#include "mc/server/commands/CommandRawText.h"
#include "mc/server/commands/CommandSelector.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/dimension/Dimension.h"

#include "config/RuntimeConfig.h"
#include "mod/TaczMod.h"
#include "debug/RenderDebug.h"
#include "model/TaczBlocks.h"
#include "nbt/AmmoItem.h"
#include "nbt/GunItem.h"
#include "nbt/PackItem.h"
#include "net/GunPackets.h"
#include "net/ReloadGunPacksPacket.h"
#include "server/TaczBlocks.h"
#include "server/Workbench.h"
#include "pack/GiveAmmoArguments.h"
#include "pack/GiveAttachmentArguments.h"
#include "server/CreativeCatalog.h"
#include "server/BulletSystem.h"
#include "server/CrawlIntent.h"
#include "server/InventoryWatch.h"
#include "server/Shooter.h"
#include "mc/network/ServerNetworkHandler.h"
#include "mc/server/ServerPlayer.h"
#ifdef TACZ_CLIENT
#include "client/ClientReload.h"
#endif

namespace tacz::server::probe {
namespace {

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

Player* originPlayer(CommandOrigin const& origin) {
    auto* entity = origin.getEntity();
    return entity && entity->isPlayer() ? static_cast<Player*>(entity) : nullptr;
}

std::atomic<uint64_t> reloadSequence{0};

} // namespace

// Command parameter structs need external linkage for LL's reflection (boost::pfr).
struct GiveGunParams {
    std::string gunId;
};
struct GiveAmmoParams { CommandRawText ammoIdAndCount; };
struct GiveAttachmentParams { CommandRawText attachmentId; };
struct AdminGunParams { CommandSelector<Actor> target; int value; };
struct AttachmentLockParams { CommandSelector<Actor> target; bool locked; };
struct ConfigStateParams { bool state; };
struct BoolEnableParams { bool enable; };
struct DebugPegboardParams { int count; };
struct DebugPegboardPosParams { int count; CommandPosition pos; };

namespace {

std::string formatLocalizedArgs(std::string msg, std::vector<std::string> const& args) {
    for (size_t i = 0; i < args.size(); ++i) {
        std::string const numbered = "%" + std::to_string(i + 1) + "$s";
        if (auto pos = msg.find(numbered); pos != std::string::npos) {
            msg.replace(pos, numbered.size(), args[i]);
            continue;
        }
        if (auto pos = msg.find("%s"); pos != std::string::npos) {
            msg.replace(pos, 2, args[i]);
        }
    }
    return msg;
}

void emitCommandErrorKeyArgs(
    CommandOrigin const& origin,
    CommandOutput& output,
    std::string const& key,
    std::vector<std::string> const& args
) {
    if (originPlayer(origin)) {
        std::vector<CommandOutputParameter> params;
        params.reserve(args.size());
        for (auto const& a : args) params.emplace_back(a);
        output.error(key, params);
        return;
    }
    output.error(formatLocalizedArgs(TaczMod::getInstance().gunPacks().localize(key, "en_us"), args));
}

void emitCommandSuccessKeyArgs(
    CommandOrigin const& origin,
    CommandOutput& output,
    std::string const& key,
    std::vector<std::string> const& args,
    int successCount
) {
    if (originPlayer(origin)) {
        std::vector<CommandOutputParameter> params;
        params.reserve(args.size());
        for (auto const& a : args) params.emplace_back(a);
        output.success(key, params);
    } else {
        output.success(formatLocalizedArgs(TaczMod::getInstance().gunPacks().localize(key, "en_us"), args));
    }
    output.mSuccessCount = successCount;
}

model::blocks::StoredDisplaySlot buildDebugGunDisplaySlot(
    pack::GunPackRegistry const& packs,
    pack::GunEntry const&        entry
) {
    auto values = pack::itemUserData({pack::ItemKind::Gun, entry.id}, &entry.data);
    CompoundTag tag;
    for (auto it = values.begin(); it != values.end(); ++it) {
        if (it->is_boolean()) tag[it.key()] = ByteTag{it->get<bool>() ? 1 : 0};
        else if (it->is_number_integer()) tag[it.key()] = IntTag{it->get<int>()};
        else if (it->is_number_float()) tag[it.key()] = FloatTag{it->get<float>()};
        else tag[it.key()] = StringTag{it->get<std::string>()};
    }
    nbt::applyDefaultBuiltInAttachments(tag, packs, entry.data);
    return model::blocks::StoredDisplaySlot{
        std::string(pack::itemType(pack::ItemKind::Gun)),
        tag.toSnbt(SnbtFormat::Minimize),
        0,
    };
}

void executePegboardStress(
    CommandOrigin const& origin,
    CommandOutput& output,
    int requested,
    bool same,
    std::optional<CommandPosition> const& optPos
) {
    constexpr int MaxGuns = 16384;
    constexpr int BoardsPerRow = 32;
    constexpr int DisplaySlots = 4;
    constexpr std::array<int, DisplaySlots> kDisplaySlots{1, 3, 9, 11};
    if (requested < 1 || requested > MaxGuns) {
        output.error("count: integer 1..16384");
        return;
    }

    auto const packs = TaczMod::getInstance().gunPacksSnapshot();
    std::vector<pack::GunEntry const*> guns;
    guns.reserve(packs->guns().size());
    for (auto const& [id, entry] : packs->guns()) {
        (void)id;
        guns.push_back(&entry);
    }
    if (guns.empty()) {
        emitCommandErrorKeyArgs(origin, output, "commands.tacz.debug.pegboard.no_guns", {});
        return;
    }
    std::sort(guns.begin(), guns.end(), [](pack::GunEntry const* a, pack::GunEntry const* b) {
        if (a->index.sort != b->index.sort) return a->index.sort < b->index.sort;
        return a->id.toString() < b->id.toString();
    });

    Dimension* dim = origin.getDimension();
    if (!dim) {
        output.error("commands.generic.dimension.notFound");
        return;
    }
    BlockSource& region = dim->getBlockSourceFromMainChunkSource();

    int const boardCount = (requested + DisplaySlots - 1) / DisplaySlots;
    int const columns = std::min(BoardsPerRow, boardCount);

    // Java Direction.fromYRot + getClockWise: 0=South(+Z)->West(-X), 1=West(-X)->North(-Z),
    // 2=North(-Z)->East(+X), 3=East(+X)->South(+Z).
    float const yaw = origin.getRotation().value_or(Vec2{0.f, 0.f}).y;
    int const dirIdx = static_cast<int>(std::floor(static_cast<double>(yaw) * 4.0 / 360.0 + 0.5)) & 3;
    constexpr std::array<std::pair<int, int>, 4> ForwardXZ{{{0, 1}, {-1, 0}, {0, -1}, {1, 0}}};
    constexpr std::array<std::pair<int, int>, 4> RightXZ{{{-1, 0}, {0, -1}, {1, 0}, {0, 1}}};
    constexpr std::array<std::string_view, 4> OppositeCardinal{"north", "east", "south", "west"};
    auto const fwd = ForwardXZ[static_cast<size_t>(dirIdx)];
    auto const right = RightXZ[static_cast<size_t>(dirIdx)];
    std::string_view const facing = OppositeCardinal[static_cast<size_t>(dirIdx)];

    BlockPos originPos{0, 0, 0};
    if (optPos) {
        originPos = optPos->getBlockPos(0x7FFFFFFF, origin, Vec3{0.f, 0.f, 0.f});
    } else {
        Vec3 const wp = origin.getWorldPosition();
        int const shiftRight = -(columns - 1) / 2;
        originPos = BlockPos{
            static_cast<int>(std::floor(wp.x)) + fwd.first * 4 + right.first * shiftRight,
            static_cast<int>(std::floor(wp.y)) + 1,
            static_cast<int>(std::floor(wp.z)) + fwd.second * 4 + right.second * shiftRight
        };
    }

    short const minY = region.getMinHeight();
    short const maxY = region.getMaxHeight();
    std::vector<BlockPos> positions;
    positions.reserve(static_cast<size_t>(boardCount));
    for (int i = 0; i < boardCount; ++i) {
        int const col = i % columns;
        int const row = i / columns;
        BlockPos const pos{
            originPos.x + right.first * col,
            originPos.y + row,
            originPos.z + right.second * col
        };
        if (pos.y < minY || pos.y >= maxY || !region.hasChunksAt(pos, 0, false) || !region.getBlock(pos).isAir()) {
            emitCommandErrorKeyArgs(origin, output, "commands.tacz.debug.pegboard.blocked", {
                fmt::format("{}, {}, {}", pos.x, pos.y, pos.z)
            });
            return;
        }
        positions.push_back(pos);
    }

    if (!Block::tryGetFromRegistry(HashedString{"tacz:gun_pegboard"})) {
        emitCommandErrorKeyArgs(origin, output, "commands.tacz.debug.pegboard.failed", {
            "0",
            fmt::format("{}, {}, {}", positions[0].x, positions[0].y, positions[0].z)
        });
        return;
    }

    size_t const distinctPrebuild =
        same ? 1 : std::min<size_t>(static_cast<size_t>(requested), guns.size());
    std::vector<model::blocks::StoredDisplaySlot> gunSlots;
    gunSlots.reserve(distinctPrebuild);
    for (size_t i = 0; i < distinctPrebuild; ++i) {
        gunSlots.push_back(buildDebugGunDisplaySlot(*packs, *guns[i]));
    }

    int placed = 0;
    for (int board = 0; board < boardCount; ++board) {
        int const slotsCount = std::min(DisplaySlots, requested - placed);
        std::array<std::optional<model::blocks::StoredDisplaySlot>, 32> slots{};
        for (int s = 0; s < slotsCount; ++s) {
            size_t const gunIdx = same ? 0 : static_cast<size_t>(placed + s) % gunSlots.size();
            slots[static_cast<size_t>(kDisplaySlots[static_cast<size_t>(s)])] = gunSlots[gunIdx];
        }
        if (!server::blocks::placeDebugPegboardWithGuns(region, positions[static_cast<size_t>(board)], facing, slots)) {
            emitCommandErrorKeyArgs(origin, output, "commands.tacz.debug.pegboard.failed", {
                std::to_string(placed),
                fmt::format("{}, {}, {}", positions[static_cast<size_t>(board)].x, positions[static_cast<size_t>(board)].y, positions[static_cast<size_t>(board)].z)
            });
            return;
        }
        placed += slotsCount;
    }

    int const distinctCount = static_cast<int>(distinctPrebuild);
    emitCommandSuccessKeyArgs(
        origin,
        output,
        "commands.tacz.debug.pegboard.success",
        {
            std::to_string(placed),
            std::to_string(boardCount),
            std::to_string(distinctCount),
            fmt::format("{}, {}, {}", originPos.x, originPos.y, originPos.z),
        },
        placed
    );
}

void broadcastServerConfig() {
    if (auto level = ll::service::getLevel()) {
        auto        cfg     = config::serverConfig();
        bool const  dbg     = debug::debugMode.load(std::memory_order_acquire);
        cfg.debugMode       = dbg;
        std::string payload = model::config::encodeJson(cfg);
        level->forEachPlayer([&](Player& p) {
            bool const isOp = p.getCommandPermissionLevel() >= CommandPermissionLevel::GameDirectors;
            net::ServerConfigSyncPacket{dbg, isOp, payload}.sendTo(p);
            return true;
        });
    }
}

void applyServerConfigUpdate(model::config::ServerGameplayConfig cfg) {
    cfg.clamp();
    config::setServerConfig(cfg, true);
    debug::debugMode.store(cfg.debugMode, std::memory_order_release);
    workbench::setTableFilterEnabled(cfg.enableDefaultGunSmithTableFilter, false);
    shooter::setShootNetworkCheck(cfg.serverShootNetworkCheck, false);
    shooter::setShootCooldownCheck(cfg.serverShootCooldownCheck, false);
    crawlintent::setCrawlPolicy(cfg.enableCrawl, cfg.enableCrawlWithoutGun);
    broadcastServerConfig();
}

void sendAuthoritativeConfigToPlayer(Player& player, bool canEdit) {
    auto       cfg = config::serverConfig();
    bool const dbg = debug::debugMode.load(std::memory_order_acquire);
    cfg.debugMode  = dbg;
    net::ServerConfigSyncPacket{dbg, canEdit, model::config::encodeJson(cfg)}.sendTo(player);
}

class ServerConfigUpdateHandler final
: public ll::network::PacketHandlerBase<ServerConfigUpdateHandler, net::ServerConfigUpdatePacket> {
public:
    void handlePacket(
        NetworkIdentifier const&          source,
        NetEventCallback&                 callback,
        ll::network::PacketSide           side,
        net::ServerConfigUpdatePacket const& packet
    ) const {
        if (side != ll::network::PacketSide::Server) return;
        auto          handler = ll::service::getServerNetworkHandler();
        ServerPlayer* sp      = handler ? handler->_getServerPlayer(source, packet.mSenderSubId) : nullptr;
        if (!sp) return;
        if (sp->getCommandPermissionLevel() < CommandPermissionLevel::GameDirectors) {
            logger().warn("[config] rejected ServerConfigUpdatePacket from non-OP player {}", sp->getRealName());
            sendAuthoritativeConfigToPlayer(*sp, false);
            return;
        }
        auto parsed = model::config::decodeServerConfig(packet.payloadJson);
        if (!parsed) {
            logger().warn("[config] ignored malformed ServerConfigUpdatePacket from {}", sp->getRealName());
            return;
        }
        ActorUniqueID const senderUid = sp->getOrCreateUniqueID();
        auto                copy      = *parsed;
        ll::thread::ServerThreadExecutor::getDefault().execute([senderUid, cfg = std::move(copy)]() mutable {
            auto level = ll::service::getLevel();
            if (!level) return;
            auto* actor = level->fetchEntity(senderUid, false);
            if (!actor || !actor->isPlayer()) return;
            auto* player = static_cast<Player*>(actor);
            if (player->getCommandPermissionLevel() < CommandPermissionLevel::GameDirectors) {
                logger().warn("[config] rejected ServerConfigUpdatePacket on server thread from {}", player->getRealName());
                sendAuthoritativeConfigToPlayer(*player, false);
                return;
            }
            applyServerConfigUpdate(std::move(cfg));
        });
    }
};

bool writePreloadOverride(bool overridePack) {
    try {
        auto const cfgDir = TaczMod::getInstance().getSelf().getModDir() / "config";
        auto const cfgPath = cfgDir / "preload.json";
        std::error_code ec;
        std::filesystem::create_directories(cfgDir, ec);
        nlohmann::json obj = nlohmann::json::object();
        if (std::ifstream in(cfgPath); in) {
            auto parsed = nlohmann::json::parse(in, nullptr, false);
            if (!parsed.is_discarded() && parsed.is_object()) obj = std::move(parsed);
        }
        obj["override"] = overridePack;
        std::ofstream out(cfgPath);
        if (out) {
            out << obj.dump(2) << '\n';
            return true;
        }
    } catch (...) {}
    return false;
}

void emitCommandKey(CommandOrigin const& origin, CommandOutput& output, std::string const& key) {
    if (originPlayer(origin)) {
        output.success(key);
    } else {
        output.success(TaczMod::getInstance().gunPacks().localize(key, "en_us"));
    }
    output.mSuccessCount = 1;
}

void emitCommandKeyWithArg(
    CommandOrigin const& origin,
    CommandOutput& output,
    std::string const& key,
    std::string const& arg
) {
    if (originPlayer(origin)) {
        output.success(key, {CommandOutputParameter{arg}});
    } else {
        auto msg = TaczMod::getInstance().gunPacks().localize(key, "en_us");
        for (std::string_view pat : {"%.3f", "%s"}) {
            if (auto pos = msg.find(pat); pos != std::string::npos) {
                msg.replace(pos, pat.size(), arg);
                break;
            }
        }
        output.success(msg);
    }
    output.mSuccessCount = 1;
}

CommandRegistry const* registeredRegistry = nullptr;

void registerCommands(CommandRegistry const* target = nullptr) {
    auto registry = target ? target : ll::service::getCommandRegistry(false).operator->();
    if (!registry || registeredRegistry == registry) return;
    registeredRegistry = registry;
    auto& command = ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
        "tacz",
        "TACZ commands",
        CommandPermissionLevel::GameDirectors
    );

    // --- Java official /tacz subcommands (OP level 2 / GameDirectors) ---
    for (auto field:{nbt::admin::Field::DummyAmmo,nbt::admin::Field::HideFlags}) {
        bool dummy=field==nbt::admin::Field::DummyAmmo;
        command.overload<AdminGunParams>().text(dummy ? "dummy" : "hide_tooltip_part")
            .required("target").required("value")
            .execute([field](CommandOrigin const& origin,CommandOutput& output,AdminGunParams const& params) {
                if (!nbt::admin::makeEdit(field,params.value))
                    return output.error("value: integer 0..2147483647");
                int modified=0;
                for (auto* target:params.target.results(origin))
                    if (target && nbt::editMainHandGun(*target,field,params.value)) ++modified;
                auto message="[TACZ] Modified "+std::to_string(modified)+" living target(s)' main-hand gun(s)";
                if (modified==0) message+="; no living target holding a gun matched";
                if (auto* player=originPlayer(origin)) player->sendMessage(message);
                if (modified==0) output.error(message);
                else output.success(message);
                output.mSuccessCount=modified; // Java returns the affected entity count.
            });
    }

    command.overload<AttachmentLockParams>().text("attachment_lock")
        .required("target").required("locked")
        .execute([](CommandOrigin const& origin, CommandOutput& output, AttachmentLockParams const& params) {
            int modified = 0;
            for (auto* target : params.target.results(origin))
                if (target && nbt::setMainHandAttachmentLock(*target, params.locked)) ++modified;
            auto message = "[TACZ] Set attachment_lock=" + std::string(params.locked ? "true" : "false")
                + " on " + std::to_string(modified) + " living target(s)' main-hand gun(s)";
            if (modified == 0) message += "; no living target holding a gun matched";
            if (auto* player = originPlayer(origin)) player->sendMessage(message);
            if (modified == 0) output.error(message);
            else output.success(message);
            output.mSuccessCount = modified; // Java returns the affected entity count.
        });

    command.overload().text("reload")
        .execute([](CommandOrigin const& origin, CommandOutput& output) {
            auto const start = std::chrono::steady_clock::now();
            TaczMod::getInstance().reloadGunPacks();
            bullet::reloadHeadshotConfig();
            workbench::reloadConfig();
            if (auto level = ll::service::getLevel()) {
                creative::onGunPacksReloadedServer(*level);
            }
            nbt::onPackReload();
            shooter::onPackReload();
            auto const seq = reloadSequence.fetch_add(1, std::memory_order_relaxed) + 1;
#ifdef TACZ_CLIENT
            client::reload::markLocalSequence(seq);
            client::reload::onPackReload();
#endif
            if (auto level = ll::service::getLevel()) {
                level->forEachPlayer([seq](Player& target) {
                    net::ReloadGunPacksPacket{seq}.sendTo(target);
                    return true;
                });
            }
            auto const elapsedMs = static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start
            ).count()) / 1000.0;
            auto packs = TaczMod::getInstance().gunPacksSnapshot();
            logger().info(
                "[TACZ] Reloaded gun packs in {:.3f} ms ({} packs, {} guns, {} ammo, {} attachments)",
                elapsedMs,
                packs->packs().size(),
                packs->guns().size(),
                packs->ammos().size(),
                packs->attachments().size()
            );
            emitCommandKeyWithArg(origin, output, "commands.tacz.reload.success", fmt::format("{:.3f}", elapsedMs));
        });

    command.overload<ConfigStateParams>().text("config").text("defaultTableLimit").required("state")
        .execute([](CommandOrigin const& origin, CommandOutput& output, ConfigStateParams const& params) {
            workbench::setTableFilterEnabled(params.state);
            auto srv = config::serverConfig();
            srv.enableDefaultGunSmithTableFilter = params.state;
            config::setServerConfig(srv, true);
            broadcastServerConfig();
            emitCommandKey(origin, output, params.state
                ? "commands.tacz.config.default_table_limit.enabled"
                : "commands.tacz.config.default_table_limit.disabled");
        });

    command.overload<ConfigStateParams>().text("config").text("serverShootNetworkCheck").required("state")
        .execute([](CommandOrigin const& origin, CommandOutput& output, ConfigStateParams const& params) {
            shooter::setShootNetworkCheck(params.state);
            auto srv = config::serverConfig();
            srv.serverShootNetworkCheck = params.state;
            config::setServerConfig(srv, true);
            broadcastServerConfig();
            emitCommandKey(origin, output, params.state
                ? "commands.tacz.config.server_shoot_network_check.enabled"
                : "commands.tacz.config.server_shoot_network_check.disabled");
        });

    command.overload<ConfigStateParams>().text("config").text("serverShootCooldownCheck").required("state")
        .execute([](CommandOrigin const& origin, CommandOutput& output, ConfigStateParams const& params) {
            shooter::setShootCooldownCheck(params.state);
            auto srv = config::serverConfig();
            srv.serverShootCooldownCheck = params.state;
            config::setServerConfig(srv, true);
            broadcastServerConfig();
            if (params.state) {
                emitCommandKey(origin, output, "commands.tacz.config.server_shoot_cooldown_check.enabled");
            } else if (originPlayer(origin)) {
                output.success("commands.tacz.config.server_shoot_cooldown_check.disabled");
                output.success("commands.tacz.config.server_shoot_cooldown_check.disabled.warning");
                output.mSuccessCount = 1;
            } else {
                emitCommandKey(origin, output, "commands.tacz.config.server_shoot_cooldown_check.disabled");
            }
        });

    command.overload<BoolEnableParams>().text("overwrite").required("enable")
        .execute([](CommandOrigin const& origin, CommandOutput& output, BoolEnableParams const& params) {
            bool const overrideVal = !params.enable;
            writePreloadOverride(overrideVal);
            auto srv = config::serverConfig();
            srv.defaultPackDebug = overrideVal;
            config::setServerConfig(srv, true);
            broadcastServerConfig();
            emitCommandKey(origin, output, overrideVal
                ? "commands.tacz.reload.overwrite_off"
                : "commands.tacz.reload.overwrite_on");
        });

    command.overload<BoolEnableParams>().text("debug").required("enable")
        .execute([](CommandOrigin const&, CommandOutput& output, BoolEnableParams const& params) {
            debug::debugMode.store(params.enable, std::memory_order_release);
            auto srv = config::serverConfig();
            srv.debugMode = params.enable;
            config::setServerConfig(srv, true);
            broadcastServerConfig();
            output.success(std::string(params.enable ? "TacZ Debug Mode is Turn On" : "TacZ Debug Mode is Turn Off"));
            output.mSuccessCount = 1;
        });

    for (bool same : {true, false}) {
        char const* modeText = same ? "same" : "different";
        command.overload<DebugPegboardParams>().text("debug").text("pegboard").required("count").text(modeText)
            .execute([same](CommandOrigin const& origin, CommandOutput& output, DebugPegboardParams const& params) {
                executePegboardStress(origin, output, params.count, same, std::nullopt);
            });
        command.overload<DebugPegboardPosParams>().text("debug").text("pegboard").required("count").text(modeText).required("pos")
            .execute([same](CommandOrigin const& origin, CommandOutput& output, DebugPegboardPosParams const& params) {
                executePegboardStress(origin, output, params.count, same, params.pos);
            });
    }

    // --- Temporary Bedrock item-grant subcommands (kept until Creative Inventory & Gun Smith Table land) ---
    command.overload<GiveGunParams>().text("give").text("gun").required("gunId")
        .execute([](CommandOrigin const& origin, CommandOutput& output, GiveGunParams const& params) {
            auto* player = originPlayer(origin);
            if (!player) return output.error("Player only");
            auto id  = pack::ResourceId::parse(params.gunId);
            auto gun = id ? TaczMod::getInstance().gunPacks().gun(*id) : nullptr;
            if (!gun) {
                player->sendMessage("[TACZ] Unknown gun id: " + params.gunId);
                return output.error("Unknown gun id");
            }
            if (!nbt::giveGun(*player, gun->id)) return output.error("Inventory full or tacz item BP unavailable");
            player->sendMessage("[TACZ] Gave " + gun->id.toString() + " (creative-tab initial NBT)");
            output.success("Gave gun: " + gun->id.toString());
        });

    command.overload<GiveAmmoParams>().text("give").text("ammo").required("ammoIdAndCount")
        .execute([](CommandOrigin const& origin, CommandOutput& output, GiveAmmoParams const& params) {
            auto* player = originPlayer(origin);
            if (!player) return output.error("Player only");
            auto args = pack::parseGiveAmmoArguments(params.ammoIdAndCount.mText);
            if (args.error == pack::GiveAmmoError::MissingId || args.error == pack::GiveAmmoError::InvalidQuotes
                || args.error == pack::GiveAmmoError::ExtraArguments)
                return output.error("Usage: /tacz give ammo <ammoId> [count]");
            if (!args.id || !TaczMod::getInstance().gunPacks().ammo(*args.id)) return output.error("Unknown ammo id");
            if (args.error == pack::GiveAmmoError::InvalidCount) return output.error("count: 1..2304");
            int left = std::clamp(args.count, 1, 64 * 36);
            int given = nbt::giveAmmo(*player, *args.id, left);
            left -= given;
            player->sendMessage("[TACZ] Gave " + std::to_string(given) + " x " + args.id->toString()
                + (left ? " (item registration or overflow drop failed)" : ""));
            if (given == 0) return output.error("Inventory full or tacz item BP unavailable");
            output.success("Gave " + std::to_string(given) + " x " + args.id->toString());
        });

    command.overload<GiveAttachmentParams>().text("give").text("attachment").required("attachmentId")
        .execute([](CommandOrigin const& origin, CommandOutput& output, GiveAttachmentParams const& params) {
            auto* player = originPlayer(origin);
            if (!player) return output.error("Player only");
            auto args = pack::parseGiveAttachmentArguments(params.attachmentId.mText);
            if (args.error != pack::GiveAmmoError::None) return output.error("Usage: /tacz give attachment <attachmentId>");
            if (!args.id || !TaczMod::getInstance().gunPacks().attachment(*args.id))
                return output.error("Unknown attachment id: " + params.attachmentId.mText);
            if (!nbt::giveAttachment(*player, *args.id)) return output.error("Inventory full or tacz item BP unavailable");
            player->sendMessage("[TACZ] Gave 1 x " + args.id->toString());
            output.success("Gave attachment: " + args.id->toString());
        });
}

ll::event::ListenerPtr commandListener;

} // namespace

void subscribeCommands() {
    if (commandListener) return;
    // Register during ServerCommandRegisterEvent per LeviLamina standard; guard against duplicate registration
    // for the same CommandRegistry pointer while still handling fresh registries on single-player world loads.
    commandListener = ll::event::EventBus::getInstance().emplaceListener<ll::event::ServerCommandRegisterEvent>(
        [](ll::event::ServerCommandRegisterEvent& event) { registerCommands(&event.commandRegistry()); }
    );
}

void load() { subscribeCommands(); }

void enable() {
    subscribeCommands();
    // On BDS or hot-reload the registry may already exist without having fired ServerCommandRegisterEvent to this listener.
    if (auto registry = ll::service::getCommandRegistry(false)) registerCommands(&*registry);
}

void disable() {
    invwatch::disable();
    if (commandListener) ll::event::EventBus::getInstance().removeListener(commandListener);
    commandListener = nullptr;
    registeredRegistry = nullptr;
}

} // namespace tacz::server::probe
