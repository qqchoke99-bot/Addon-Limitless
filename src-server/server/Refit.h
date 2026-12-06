#pragma once

// Server side of the refit screen: authoritative handling of RefitRequestPacket.
// Every decoded request that passes the per-player sequence guard gets exactly one
// RefitResultPacket; the attachment transaction itself is nbt::attachInventoryItemDetailed /
// detachInventoryItemDetailed.
namespace tacz::server::refit {

void enable();
void disable();

} // namespace tacz::server::refit
