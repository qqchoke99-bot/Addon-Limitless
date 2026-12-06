#pragma once
#include <string>
#include "nbt/AttachmentItem.h"
class Player;

// Server-only gun stack edits behind the refit screen: variant, slot adapter, laser colour.
// Same transaction shape as attachInventoryItemDetailed: facts come from the held gun stack and the
// pack registry (never from the request), a pure decision (gun/RefitChange.h) accepts or refuses,
// then one balanced slot write with read-back verification and rollback, then a single-slot sync.
// An empty RefitOutcome::error means success. Must run on the server command thread.
namespace tacz::nbt {
// type: slot constant (SCOPE ...). variantId empty = standard look. Edits "Variant" on the installed attachment.
RefitOutcome setVariantDetailed(Player& player, std::string const& type, std::string const& variantId);
// adapterId empty = no adapter. Edits gun root "SlotAdapters/<TYPE>". Never unloads the installed attachment.
RefitOutcome setAdapterDetailed(Player& player, std::string const& type, std::string const& adapterId);
// type empty = the gun's own colour (root "LaserColor"), else the attachment installed in that slot.
RefitOutcome setLaserColorDetailed(Player& player, std::string const& type, int color);
}
