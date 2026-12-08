#pragma once
#include <optional>
#include <string>
#include "gun/AttachmentExchange.h"
class Player;
namespace tacz::nbt {
// Empty result means success. Mutations run only on the server command thread.
std::string attachInventoryItem(Player& player,int sourceSlot);
std::string detachInventoryItem(Player& player,std::string const& type);
// Same transactions. rejection is set only when the pure decision refused the request;
// a non-empty error without it is a serialization, write or rollback failure.
struct RefitOutcome {
    std::string error;
    std::optional<gun::AttachmentRejection> rejection;
};
RefitOutcome attachInventoryItemDetailed(Player& player,int sourceSlot);
RefitOutcome attachVirtualOemDetailed(Player& player,std::string const& type,std::string const& attachmentId);
RefitOutcome detachInventoryItemDetailed(Player& player,std::string const& type);
}
