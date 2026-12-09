#include "gun/Refit.h"

#include <algorithm>

#include "gun/AttachmentInstall.h"
#include "gun/AttachmentVariants.h"
#include "gun/InstalledAttachments.h"

namespace tacz::gun::refit {
namespace {

using nlohmann::json;

// The pack index stores the serialized name ("scope"); the rules use the constant ("SCOPE").
std::string_view constantType(std::string_view serialized) {
    for (auto const& names : AttachmentTypes) {
        if (names.serialized == serialized || names.constant == serialized) return names.constant;
    }
    return serialized;
}

// NbtReader over a JSON tree: mode 0 asks for the tag type (a Byte is 1), mode 1 for
// the value. hasAttachmentLock and friends depend on that distinction.
NbtReader readerFor(json const& root) {
    return [&root](std::vector<std::string> const& path, std::string const& key, int mode) -> json {
        json const* node = &root;
        for (auto const& step : path) {
            if (!node->is_object() || !node->contains(step)) return json();
            node = &node->at(step);
        }
        if (!node->is_object() || !node->contains(key)) return json();
        auto const& value = node->at(key);
        if (mode == 0) {
            // nlohmann::json::value_t::boolean_tag is 4; the Java/NBT byte tag is 1.
            return json(value.is_boolean() ? 1 : static_cast<int>(value.type()));
        }
        return value;
    };
}

std::string normalized(std::string_view text) {
    auto id = parseAttachmentId(text);
    return id ? *id : std::string(text);
}

// Java layout: gun root "Attachment<SCOPE>" holds the serialized ItemStack, and the
// attachment's pack path is in that stack's tag as "AttachmentId".
json const* slotStack(json const& gunNbt, std::string_view type) {
    if (!gunNbt.is_object()) return nullptr;
    auto it = gunNbt.find("Attachment" + std::string(type));
    if (it == gunNbt.end() || !it->is_object()) return nullptr;
    return &*it;
}

json stackFor(pack::ResourceId const& attachmentId) {
    json stack = json::object();
    stack["id"]    = "tacz:attachment";
    stack["Count"] = 1;
    stack["tag"]   = json::object({ { "AttachmentId", attachmentId.toString() } });
    return stack;
}

json emptyStack() {
    json stack = json::object();
    stack["id"]    = "minecraft:air";
    stack["Count"] = 0;
    return stack;
}

LocalRefit refuse(AttachmentRejection why) {
    LocalRefit out;
    out.rejection = why;
    return out;
}

} // namespace

std::string installedAttachment(json const& gunNbt, std::string_view slotType) {
    auto stack = slotStack(gunNbt, slotType);
    if (!stack) return {};
    if (stack->contains("Count")) {
        auto const& count = stack->at("Count");
        if (count.is_number_integer() && count.get<int>() <= 0) return {};
    }
    if (stack->contains("id") && stack->at("id").is_string() &&
        stack->at("id").get<std::string>() == "minecraft:air") {
        return {};
    }
    if (!stack->contains("tag") || !stack->at("tag").is_object()) return {};
    auto const& tag = stack->at("tag");
    if (!tag.contains("AttachmentId") || !tag.at("AttachmentId").is_string()) return {};
    return normalized(tag.at("AttachmentId").get<std::string>());
}

bool writeSlot(json& gunNbt, std::string_view slotType, pack::ResourceId const& attachmentId) {
    if (!gunNbt.is_object() || !validAttachmentType(slotType)) return false;
    gunNbt["Attachment" + std::string(slotType)] = stackFor(attachmentId);
    // An adapter chosen for the old attachment no longer applies.
    if (gunNbt.contains(adapter::StoreKey) && gunNbt.at(adapter::StoreKey).is_object()) {
        gunNbt[adapter::StoreKey].erase(std::string(slotType));
    }
    return true;
}

bool clearSlot(json& gunNbt, std::string_view slotType) {
    if (!gunNbt.is_object() || !validAttachmentType(slotType)) return false;
    gunNbt["Attachment" + std::string(slotType)] = emptyStack();
    return true;
}

LocalRefit installFromInventory(pack::GunPackRegistry const& packs,
    pack::ResourceId const& gunId, pack::GunData const& gun, json const& rawNbt,
    std::string const& slotType, pack::ResourceId const& attachmentId) {
    // A freshly crafted gun carries no NBT at all, which is not an error.
    json const gunNbt = rawNbt.is_object() ? rawNbt : json::object();
    if (!validAttachmentType(slotType)) return refuse(AttachmentRejection::TypeNotAllowed);

    // The type comes from the registry, never from a caller claim.
    auto entry = packs.attachment(attachmentId);
    if (!entry) return refuse(AttachmentRejection::NotAttachment);
    if (constantType(entry->index.type) != slotType) return refuse(AttachmentRejection::TypeNotAllowed);

    auto const& allowed = gun.allowAttachmentTypes;
    bool typeAllowed = allowAttachmentType(&allowed, slotType);
    // A selected slot adapter can replace the gun's own allow list for that slot.
    auto adapters = packs.adapterRules();
    std::string adapterId;
    if (gunNbt.contains(adapter::StoreKey) && gunNbt.at(adapter::StoreKey).is_object()) {
        auto const& store = gunNbt.at(adapter::StoreKey);
        if (store.contains(slotType) && store.at(slotType).is_string()) {
            adapterId = store.at(slotType).get<std::string>();
        }
    }
    bool attachmentAllowed = false;
    if (!adapterId.empty()) {
        auto it = adapters.find(adapterId);
        attachmentAllowed = it != adapters.end() && constantType(it->second.slot) == slotType &&
            adapter::allows(it->second, attachmentId.toString(), packs.ruleTags());
    } else {
        attachmentAllowed = allowListContains(normalized(gunId.toString()),
            normalized(attachmentId.toString()), packs.ruleTags());
    }

    // The lock is a hard stop before any of the exchange rules run.
    if (hasAttachmentLock(readerFor(gunNbt))) return refuse(AttachmentRejection::Locked);

    // Reuse the server's guards with the facts a single player can actually know: the
    // gun slot is always valid locally, nothing else is running, and the selected stack
    // is the one being installed.
    AttachmentExchangeInput facts;
    facts.isGun             = true;
    facts.inventorySize     = 2;
    facts.gunSlot           = 0;
    facts.selected.isAttachment = true;
    facts.selected.slot     = 1;
    facts.selected.type     = slotType;
    facts.locked            = false;
    facts.current.present   = !installedAttachment(gunNbt, slotType).empty();
    facts.typeAllowed       = typeAllowed;
    facts.attachmentAllowed = attachmentAllowed;
    facts.freeSlots         = 1;

    auto decision = decideAttachmentRefit(facts);
    if (!decision.accepted()) return refuse(decision.rejection);

    LocalRefit out;
    out.ok     = true;
    out.action = decision.action;
    out.type   = slotType;
    out.gunNbt = gunNbt;
    auto previous = installedAttachment(out.gunNbt, slotType);
    if (!previous.empty() && previous != attachmentId.toString()) out.returned = previous;
    writeSlot(out.gunNbt, slotType, attachmentId);
    out.installed = attachmentId.toString();
    out.changed   = true;
    return out;
}

LocalRefit unloadToInventory(pack::GunPackRegistry const& packs,
    pack::ResourceId const& gunId, json const& rawNbt, std::string const& slotType) {
    (void)packs;
    (void)gunId;
    // Nothing installed (or no NBT at all) is reported as an empty slot, not an error.
    json const gunNbt = rawNbt.is_object() ? rawNbt : json::object();
    if (!validAttachmentType(slotType)) return refuse(AttachmentRejection::TypeNotAllowed);

    LocalRefit out;
    out.type = slotType;
    if (hasAttachmentLock(readerFor(gunNbt))) return refuse(AttachmentRejection::Locked);
    auto installed = installedAttachment(gunNbt, slotType);
    if (installed.empty()) return refuse(AttachmentRejection::EmptySlot);

    out.ok        = true;
    out.action    = AttachmentExchangeAction::UnloadToInventory;
    out.returned  = installed;
    out.gunNbt    = gunNbt;
    clearSlot(out.gunNbt, slotType);
    out.changed   = true;
    return out;
}

char const* rejectionMessage(AttachmentRejection rejection) {
    switch (rejection) {
    case AttachmentRejection::None:                 return "OK";
    case AttachmentRejection::BadSlotIndex:         return "Bad slot";
    case AttachmentRejection::NotGun:               return "Not a gun";
    case AttachmentRejection::Locked:               return "Attachments are locked";
    case AttachmentRejection::NotAttachment:        return "That is not an attachment";
    case AttachmentRejection::TypeNotAllowed:       return "This gun has no such slot";
    case AttachmentRejection::AttachmentNotAllowed: return "This gun does not accept that attachment";
    case AttachmentRejection::NoFreeSlot:           return "No free inventory slot";
    case AttachmentRejection::EmptySlot:            return "Nothing installed";
    case AttachmentRejection::SameInventorySlot:    return "Same slot";
    case AttachmentRejection::UnknownVariant:       return "Unknown variant";
    case AttachmentRejection::VariantNotApplicable: return "That variant does not fit this attachment";
    case AttachmentRejection::AdapterNotAvailable:  return "Adapter not available for this gun";
    case AttachmentRejection::AdapterInUse:         return "Unload the attachment first";
    case AttachmentRejection::NotEditable:          return "Not editable";
    }
    return "Refused";
}

} // namespace tacz::gun::refit
