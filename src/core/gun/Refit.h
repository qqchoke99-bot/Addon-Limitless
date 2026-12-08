#pragma once

// M7 — the single-player refit path on Android.
//
// The Windows mod draws its own refit screen and sends `ClientMessageRefitGun` to the
// server. On Android there is no GUI layer and, in single player, no separate server to
// ask, so a click has to be committed locally. Everything a click needs — the allow
// list, slot adapters, variants, laser colour, the lock — is already ported:
//
//   * `AttachmentVariants.h` — what the screen offers (variant/adapter/laser lists)
//   * `AttachmentExchange.h` — the guards a refit request must pass
//   * `AttachmentInstall.h`  — the NBT writes, one per slot
//   * `RefitProtocol.h`      — the multiplayer wire format, reused unchanged
//
// This file adds only the part that was missing: an `installFromInventory` /
// `unloadToInventory` pair that decides the same thing the server would decide, and
// returns the NBT edits plus what has to go back into the inventory.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "gun/AttachmentExchange.h"
#include "gun/AttachmentRules.h"

namespace tacz::pack {
class GunPackRegistry;
struct GunData;
struct ResourceId;
}

namespace tacz::gun::refit {

// A refit action decided locally, ready for the bridge to commit.
struct LocalRefit {
    bool                        ok = false;
    AttachmentRejection         rejection = AttachmentRejection::None;
    AttachmentExchangeAction    action = AttachmentExchangeAction::None;
    std::string                 type;          // slot constant, e.g. "SCOPE"
    std::string                 installed;     // attachment now in that slot, empty when unloaded
    std::string                 returned;      // attachment that must go back to the inventory
    nlohmann::json              gunNbt;        // the updated gun NBT when `ok && changed`
    bool                        changed = false;
};

// `slot` describes the attachment stack the player has selected in the inventory.
// Nothing is trusted from the caller beyond that stack: the type is read from the
// registry, and the allow list decides whether this gun accepts it.
[[nodiscard]] LocalRefit installFromInventory(pack::GunPackRegistry const& packs,
    pack::ResourceId const& gunId, pack::GunData const& gun, nlohmann::json const& gunNbt,
    std::string const& slotType, pack::ResourceId const& attachmentId);

// Removes whatever is in `slotType` and hands it back to the inventory.
[[nodiscard]] LocalRefit unloadToInventory(pack::GunPackRegistry const& packs,
    pack::ResourceId const& gunId, nlohmann::json const& gunNbt, std::string const& slotType);

// The installed attachment path of one slot, read from the gun's NBT. Empty when the
// slot is empty or the stack is not an attachment.
[[nodiscard]] std::string installedAttachment(nlohmann::json const& gunNbt, std::string_view slotType);

// Commit helpers shared with the bridge; they keep the "one stack per slot" invariant.
bool writeSlot(nlohmann::json& gunNbt, std::string_view slotType, pack::ResourceId const& attachmentId);
bool clearSlot(nlohmann::json& gunNbt, std::string_view slotType);

// Human-readable refusal, for the action bar.
[[nodiscard]] char const* rejectionMessage(AttachmentRejection rejection);

} // namespace tacz::gun::refit
