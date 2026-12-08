#include "server/Refit.h"

#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/player/PlayerDisconnectEvent.h"
#include "ll/api/io/Logger.h"
#include "ll/api/network/packet/Packet.h"
#include "ll/api/service/Bedrock.h"

#include "mc/legacy/ActorUniqueID.h"
#include "mc/network/ServerNetworkHandler.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"

#include "gun/RefitOutcome.h"
#include "gun/RefitProtocol.h"
#include "mod/TaczMod.h"
#include "nbt/AttachmentItem.h"
#include "nbt/GunItem.h"
#include "nbt/RefitChange.h"
#include "net/RefitPackets.h"

namespace tacz::server::refit {
namespace {

using gun::refit::Kind;
using gun::refit::Status;

// The request guard is the only state kept here; it is touched from the packet handler and the
// disconnect listener. The inventory transaction itself needs no lock of ours.
std::mutex                                           mutex;
std::unordered_map<int64_t, gun::refit::SequenceGuard> guards; // by ActorUniqueID
ll::event::ListenerPtr                               disconnectListener;

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

Player* senderOf(NetworkIdentifier const& netId, SubClientId subId) {
    auto handler = ll::service::getServerNetworkHandler();
    return handler ? handler->_getServerPlayer(netId, subId) : nullptr;
}

char const* kindName(Kind kind) {
    switch (kind) {
    case Kind::Install: return "install";
    case Kind::Unload: return "unload";
    case Kind::SetVariant: return "set-variant";
    case Kind::SetAdapter: return "set-adapter";
    case Kind::SetLaserColor: return "set-laser-color";
    case Kind::InstallVirtual: return "install-virtual";
    default: return "unknown";
    }
}
char const* statusName(Status status) {
    switch (status) {
    case Status::Success: return "success";
    case Status::Refused: return "refused";
    case Status::NoSpace: return "no-space";
    case Status::Stale: return "stale";
    default: return "error";
    }
}

struct Verdict {
    Status      status;
    std::string reason;
};

Verdict execute(Player& player, gun::refit::Request const& request) {
    if (!player.isAlive() || player.isDead() || player.isSpectator()) return {Status::Refused, "player cannot refit"};
    auto item = nbt::readGun(player.getSelectedItem());
    if (request.gunSlot != player.getSelectedItemSlot() || !item || request.gunId != item->gunId.toString())
        return {Status::Stale, "held gun differs from the request"};
    nbt::RefitOutcome outcome;
    auto type = [&] { return std::string(gun::refit::typeOf(request.arg).value_or(std::string_view{})); };
    switch (request.kind) {
    case Kind::Install: outcome = nbt::attachInventoryItemDetailed(player, request.arg); break;
    case Kind::Unload: outcome = nbt::detachInventoryItemDetailed(player, type()); break;
    case Kind::SetVariant: outcome = nbt::setVariantDetailed(player, type(), request.id); break;
    case Kind::SetAdapter: outcome = nbt::setAdapterDetailed(player, type(), request.id); break;
    case Kind::SetLaserColor: outcome = nbt::setLaserColorDetailed(player, type(), request.value); break;
    case Kind::InstallVirtual: outcome = nbt::attachVirtualOemDetailed(player, type(), request.id); break;
    default: return {Status::Error, "unknown kind"};
    }
    return {gun::refit::statusOf(outcome.error, outcome.rejection), outcome.error};
}

void handleRequest(Player& player, gun::refit::Request const& request) {
    {
        std::lock_guard lock(mutex);
        if (!guards[player.getOrCreateUniqueID().rawID].accept(request.sequence)) return; // replayed or reordered
    }
    auto verdict = execute(player, request);
    if (verdict.status == Status::Success)
        logger().info("[refit] {} {} success gun={}", player.getRealName(), kindName(request.kind), request.gunId);
    else
        logger().info("[refit] {} {} {} gun={} reason={}", player.getRealName(), kindName(request.kind),
            statusName(verdict.status), request.gunId, verdict.reason);
    net::RefitResultPacket{gun::refit::Result{request.sequence, request.kind, verdict.status}}.sendTo(player);
}

// A request with a readable header but an unknown kind or a malformed body: the sequence guard still
// applies, the answer is Error, nothing is executed.
void handleRejected(Player& player, gun::refit::Rejected const& rejected) {
    {
        std::lock_guard lock(mutex);
        if (!guards[player.getOrCreateUniqueID().rawID].accept(rejected.sequence)) return;
    }
    logger().info("[refit] {} {} error reason=request not understood", player.getRealName(), kindName(rejected.kind));
    net::RefitResultPacket{gun::refit::Result{rejected.sequence, rejected.kind, Status::Error}}.sendTo(player);
}

class RefitRequestHandler final : public ll::network::PacketHandlerBase<RefitRequestHandler, net::RefitRequestPacket> {
public:
    void handlePacket(NetworkIdentifier const& id, NetEventCallback&, ll::network::PacketSide, net::RefitRequestPacket const& packet) const {
        if (!packet.request && !packet.rejected) return;
        auto* player = senderOf(id, packet.mSenderSubId);
        if (!player) return;
        if (packet.request) handleRequest(*player, *packet.request);
        else handleRejected(*player, *packet.rejected);
    }
};

} // namespace

void enable() {
    disconnectListener = ll::event::EventBus::getInstance().emplaceListener<ll::event::PlayerDisconnectEvent>(
        [](ll::event::PlayerDisconnectEvent& event) {
            std::lock_guard lock(mutex);
            guards.erase(event.self().getOrCreateUniqueID().rawID);
        });
}

void disable() {
    if (disconnectListener) ll::event::EventBus::getInstance().removeListener(disconnectListener);
    disconnectListener = nullptr;
    std::lock_guard lock(mutex);
    guards.clear();
}

} // namespace tacz::server::refit
