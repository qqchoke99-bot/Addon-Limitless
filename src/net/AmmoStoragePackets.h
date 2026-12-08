#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <system_error>
#include <vector>

#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"
#include "model/AmmoStorage.h"

namespace tacz::net {

struct AmmoStorageWireEntry {
    int32_t     id                = 0;
    std::string ammoId;
    std::string userDataJson;
    int64_t     count             = 0;
    int32_t     stackSize         = model::ammostorage::MaxStackSizeDefault;
    int64_t     remainingCapacity = 0;
    bool operator==(AmmoStorageWireEntry const&) const = default;
};

struct AmmoStorageCursorWire {
    bool        empty = true;
    std::string itemName;
    int32_t     count = 0;
    int32_t     aux   = 0;
    std::string userDataSnbt;
    bool operator==(AmmoStorageCursorWire const&) const = default;
};

enum class AmmoStorageClickAction : uint8_t {
    Pickup            = 0,
    PickupHalf        = 1,
    QuickMove         = 2,
    PlayerQuickMove   = 3,
    DoubleClickGather = 4,
    HotbarSwap        = 5,
    DropOne           = 6,
    DropAll           = 7,
    DropCursorOne     = 8,
    DropCursorAll     = 9,
    DragSplit         = 10,
};

namespace ammo_storage_detail {

inline constexpr uint32_t ProtocolRevision      = 2;
inline constexpr size_t   MaxBlockNameLength    = 128;
inline constexpr size_t   MaxItemNameLength     = 256;
inline constexpr size_t   MaxAmmoIdLength       = 256;
inline constexpr size_t   MaxUserDataJsonLength = 65536;
inline constexpr size_t   MaxDragSlots          = 36;

inline Bedrock::Result<void> badMessage() {
    return nonstd::make_unexpected(
        Bedrock::ErrorInfo<std::error_code>{std::make_error_code(std::errc::bad_message)}
    );
}

inline void writeWireEntries(BinaryStream& stream, std::vector<AmmoStorageWireEntry> const& entries) {
    uint32_t const count = static_cast<uint32_t>(
        std::min<size_t>(entries.size(), static_cast<size_t>(model::ammostorage::MaxAmmoTypes))
    );
    stream.writeUnsignedVarInt(count, nullptr, nullptr);
    for (uint32_t i = 0; i < count; ++i) {
        auto const& e = entries[i];
        stream.writeSignedInt(e.id, nullptr, nullptr);
        stream.writeString(e.ammoId, nullptr, nullptr);
        stream.writeString(e.userDataJson, nullptr, nullptr);
        stream.writeSignedInt64(e.count, nullptr, nullptr);
        stream.writeSignedInt(e.stackSize, nullptr, nullptr);
        stream.writeSignedInt64(e.remainingCapacity, nullptr, nullptr);
    }
}

inline Bedrock::Result<void> readWireEntries(
    ReadOnlyBinaryStream&              stream,
    std::vector<AmmoStorageWireEntry>& out
) {
    out.clear();
    auto sizeRes = stream.getUnsignedVarInt();
    if (!sizeRes) return nonstd::make_unexpected(sizeRes.error());
    uint32_t const size = *sizeRes;
    if (size > static_cast<uint32_t>(model::ammostorage::MaxAmmoTypes)) {
        return badMessage();
    }
    out.reserve(size);
    for (uint32_t i = 0; i < size; ++i) {
        auto idRes = stream.getSignedInt();
        if (!idRes) return nonstd::make_unexpected(idRes.error());
        auto ammoRes = stream.getString(MaxAmmoIdLength);
        if (!ammoRes) return nonstd::make_unexpected(ammoRes.error());
        auto tagRes = stream.getString(MaxUserDataJsonLength);
        if (!tagRes) return nonstd::make_unexpected(tagRes.error());
        auto countRes = stream.getSignedInt64();
        if (!countRes) return nonstd::make_unexpected(countRes.error());
        auto stackRes = stream.getSignedInt();
        if (!stackRes) return nonstd::make_unexpected(stackRes.error());
        auto remRes = stream.getSignedInt64();
        if (!remRes) return nonstd::make_unexpected(remRes.error());

        if (*idRes < 0 || ammoRes->empty() || *countRes <= 0 || *stackRes < 1 || *remRes < 0) {
            return badMessage();
        }
        out.push_back(AmmoStorageWireEntry{
            *idRes,
            std::move(*ammoRes),
            std::move(*tagRes),
            *countRes,
            *stackRes,
            *remRes,
        });
    }
    return {};
}

inline void writeCursorWire(BinaryStream& stream, AmmoStorageCursorWire const& cursor) {
    bool const present = !cursor.empty && !cursor.itemName.empty() && cursor.count > 0;
    stream.writeBool(present, nullptr, nullptr);
    if (!present) return;
    stream.writeString(cursor.itemName, nullptr, nullptr);
    stream.writeSignedInt(cursor.count, nullptr, nullptr);
    stream.writeSignedInt(cursor.aux, nullptr, nullptr);
    stream.writeString(cursor.userDataSnbt, nullptr, nullptr);
}

inline Bedrock::Result<void> readCursorWire(ReadOnlyBinaryStream& stream, AmmoStorageCursorWire& out) {
    out = AmmoStorageCursorWire{};
    auto presentRes = stream.getBool();
    if (!presentRes) return nonstd::make_unexpected(presentRes.error());
    if (!*presentRes) return {};

    auto nameRes = stream.getString(MaxItemNameLength);
    if (!nameRes) return nonstd::make_unexpected(nameRes.error());
    auto countRes = stream.getSignedInt();
    if (!countRes) return nonstd::make_unexpected(countRes.error());
    auto auxRes = stream.getSignedInt();
    if (!auxRes) return nonstd::make_unexpected(auxRes.error());
    auto snbtRes = stream.getString(MaxUserDataJsonLength);
    if (!snbtRes) return nonstd::make_unexpected(snbtRes.error());

    if (nameRes->empty() || *countRes <= 0) {
        return badMessage();
    }
    out.empty        = false;
    out.itemName     = std::move(*nameRes);
    out.count        = *countRes;
    out.aux          = *auxRes;
    out.userDataSnbt = std::move(*snbtRes);
    return {};
}

} // namespace ammo_storage_detail

// Server -> Client: opens the Ammo Storage screen with initial state and entries.
class AmmoStorageOpenPacket final : public ll::network::PacketBase<AmmoStorageOpenPacket> {
public:
    static constexpr uint                    PacketVersion{ammo_storage_detail::ProtocolRevision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool                    Optional{false};

    int32_t                           x              = 0;
    int32_t                           y              = 0;
    int32_t                           z              = 0;
    std::string                       blockName;
    int32_t                           containerId    = 0;
    int32_t                           capacityStacks = 0;
    int64_t                           usedStacks     = 0;
    std::vector<AmmoStorageWireEntry> entries;
    AmmoStorageCursorWire             cursor;

    AmmoStorageOpenPacket() = default;
    AmmoStorageOpenPacket(
        int32_t                           bx,
        int32_t                           by,
        int32_t                           bz,
        std::string                       block,
        int32_t                           cid,
        int32_t                           capStacks,
        int64_t                           used,
        std::vector<AmmoStorageWireEntry> items,
        AmmoStorageCursorWire             cur = {}
    )
    : x(bx),
      y(by),
      z(bz),
      blockName(std::move(block)),
      containerId(cid),
      capacityStacks(capStacks),
      usedStacks(used),
      entries(std::move(items)),
      cursor(std::move(cur)) {}

    void write(BinaryStream& stream) const override {
        stream.writeSignedInt(x, nullptr, nullptr);
        stream.writeSignedInt(y, nullptr, nullptr);
        stream.writeSignedInt(z, nullptr, nullptr);
        stream.writeString(blockName, nullptr, nullptr);
        stream.writeSignedInt(containerId, nullptr, nullptr);
        stream.writeSignedInt(capacityStacks, nullptr, nullptr);
        stream.writeSignedInt64(usedStacks, nullptr, nullptr);
        ammo_storage_detail::writeWireEntries(stream, entries);
        ammo_storage_detail::writeCursorWire(stream, cursor);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto xRes = stream.getSignedInt();
        if (!xRes) return nonstd::make_unexpected(xRes.error());
        auto yRes = stream.getSignedInt();
        if (!yRes) return nonstd::make_unexpected(yRes.error());
        auto zRes = stream.getSignedInt();
        if (!zRes) return nonstd::make_unexpected(zRes.error());
        auto blockRes = stream.getString(ammo_storage_detail::MaxBlockNameLength);
        if (!blockRes) return nonstd::make_unexpected(blockRes.error());
        auto cidRes = stream.getSignedInt();
        if (!cidRes) return nonstd::make_unexpected(cidRes.error());
        auto capRes = stream.getSignedInt();
        if (!capRes) return nonstd::make_unexpected(capRes.error());
        auto usedRes = stream.getSignedInt64();
        if (!usedRes) return nonstd::make_unexpected(usedRes.error());
        if (*capRes < 0 || *usedRes < 0) return ammo_storage_detail::badMessage();

        std::vector<AmmoStorageWireEntry> parsedEntries;
        if (auto entriesRes = ammo_storage_detail::readWireEntries(stream, parsedEntries); !entriesRes) {
            return entriesRes;
        }
        AmmoStorageCursorWire parsedCursor;
        if (auto cursorRes = ammo_storage_detail::readCursorWire(stream, parsedCursor); !cursorRes) {
            return cursorRes;
        }

        x              = *xRes;
        y              = *yRes;
        z              = *zRes;
        blockName      = std::move(*blockRes);
        containerId    = *cidRes;
        capacityStacks = *capRes;
        usedStacks     = *usedRes;
        entries        = std::move(parsedEntries);
        cursor         = std::move(parsedCursor);
        return {};
    }
};

// Server -> Client: refreshes Ammo Storage contents and cursor while the screen is open.
class AmmoStorageContentsPacket final : public ll::network::PacketBase<AmmoStorageContentsPacket> {
public:
    static constexpr uint                    PacketVersion{ammo_storage_detail::ProtocolRevision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool                    Optional{false};

    int32_t                           containerId    = 0;
    int32_t                           capacityStacks = 0;
    int64_t                           usedStacks     = 0;
    std::vector<AmmoStorageWireEntry> entries;
    AmmoStorageCursorWire             cursor;

    AmmoStorageContentsPacket() = default;
    AmmoStorageContentsPacket(
        int32_t                           cid,
        int32_t                           capStacks,
        int64_t                           used,
        std::vector<AmmoStorageWireEntry> items,
        AmmoStorageCursorWire             cur = {}
    )
    : containerId(cid),
      capacityStacks(capStacks),
      usedStacks(used),
      entries(std::move(items)),
      cursor(std::move(cur)) {}

    void write(BinaryStream& stream) const override {
        stream.writeSignedInt(containerId, nullptr, nullptr);
        stream.writeSignedInt(capacityStacks, nullptr, nullptr);
        stream.writeSignedInt64(usedStacks, nullptr, nullptr);
        ammo_storage_detail::writeWireEntries(stream, entries);
        ammo_storage_detail::writeCursorWire(stream, cursor);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto cidRes = stream.getSignedInt();
        if (!cidRes) return nonstd::make_unexpected(cidRes.error());
        auto capRes = stream.getSignedInt();
        if (!capRes) return nonstd::make_unexpected(capRes.error());
        auto usedRes = stream.getSignedInt64();
        if (!usedRes) return nonstd::make_unexpected(usedRes.error());
        if (*capRes < 0 || *usedRes < 0) return ammo_storage_detail::badMessage();

        std::vector<AmmoStorageWireEntry> parsedEntries;
        if (auto entriesRes = ammo_storage_detail::readWireEntries(stream, parsedEntries); !entriesRes) {
            return entriesRes;
        }
        AmmoStorageCursorWire parsedCursor;
        if (auto cursorRes = ammo_storage_detail::readCursorWire(stream, parsedCursor); !cursorRes) {
            return cursorRes;
        }

        containerId    = *cidRes;
        capacityStacks = *capRes;
        usedStacks     = *usedRes;
        entries        = std::move(parsedEntries);
        cursor         = std::move(parsedCursor);
        return {};
    }
};

// Client -> Server: virtual storage slot click, player slot click, hotbar swap, drop, or drag-split.
class AmmoStorageClickPacket final : public ll::network::PacketBase<AmmoStorageClickPacket> {
public:
    static constexpr uint                    PacketVersion{ammo_storage_detail::ProtocolRevision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool                    Optional{false};

    int32_t              containerId = 0;
    int32_t              entryId     = -1; // -1 for empty virtual slot or non-storage action
    uint8_t              action      = static_cast<uint8_t>(AmmoStorageClickAction::Pickup);
    int32_t              playerSlot  = -1;
    int32_t              auxParam    = 0;  // hotbarSlot (0..8) for HotbarSwap, dragMode (0/1) for DragSplit
    std::vector<int32_t> dragSlots;

    AmmoStorageClickPacket() = default;
    AmmoStorageClickPacket(
        int32_t              cid,
        int32_t              eid,
        uint8_t              act,
        int32_t              pSlot   = -1,
        int32_t              aux     = 0,
        std::vector<int32_t> dragged = {}
    )
    : containerId(cid),
      entryId(eid),
      action(act),
      playerSlot(pSlot),
      auxParam(aux),
      dragSlots(std::move(dragged)) {}

    void write(BinaryStream& stream) const override {
        stream.writeSignedInt(containerId, nullptr, nullptr);
        stream.writeSignedInt(entryId, nullptr, nullptr);
        stream.writeByte(action, nullptr, nullptr);
        stream.writeSignedInt(playerSlot, nullptr, nullptr);
        stream.writeSignedInt(auxParam, nullptr, nullptr);
        uint32_t const count =
            static_cast<uint32_t>(std::min(dragSlots.size(), ammo_storage_detail::MaxDragSlots));
        stream.writeUnsignedVarInt(count, nullptr, nullptr);
        for (uint32_t i = 0; i < count; ++i) {
            stream.writeSignedInt(dragSlots[i], nullptr, nullptr);
        }
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto cidRes = stream.getSignedInt();
        if (!cidRes) return nonstd::make_unexpected(cidRes.error());
        auto eidRes = stream.getSignedInt();
        if (!eidRes) return nonstd::make_unexpected(eidRes.error());
        auto actRes = stream.getByte();
        if (!actRes) return nonstd::make_unexpected(actRes.error());
        auto slotRes = stream.getSignedInt();
        if (!slotRes) return nonstd::make_unexpected(slotRes.error());
        auto auxRes = stream.getSignedInt();
        if (!auxRes) return nonstd::make_unexpected(auxRes.error());
        auto dragCountRes = stream.getUnsignedVarInt();
        if (!dragCountRes) return nonstd::make_unexpected(dragCountRes.error());
        if (*actRes > static_cast<uint8_t>(AmmoStorageClickAction::DragSplit)
            || *dragCountRes > static_cast<uint32_t>(ammo_storage_detail::MaxDragSlots)) {
            return ammo_storage_detail::badMessage();
        }
        std::vector<int32_t> parsedDrag;
        parsedDrag.reserve(*dragCountRes);
        for (uint32_t i = 0; i < *dragCountRes; ++i) {
            auto sRes = stream.getSignedInt();
            if (!sRes) return nonstd::make_unexpected(sRes.error());
            parsedDrag.push_back(*sRes);
        }

        containerId = *cidRes;
        entryId     = *eidRes;
        action      = *actRes;
        playerSlot  = *slotRes;
        auxParam    = *auxRes;
        dragSlots   = std::move(parsedDrag);
        return {};
    }
};

// Client -> Server: notifies server when the Ammo Storage screen is closed.
class AmmoStorageClosePacket final : public ll::network::PacketBase<AmmoStorageClosePacket> {
public:
    static constexpr uint                    PacketVersion{ammo_storage_detail::ProtocolRevision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool                    Optional{false};

    int32_t containerId = 0;

    AmmoStorageClosePacket() = default;
    explicit AmmoStorageClosePacket(int32_t cid) : containerId(cid) {}

    void write(BinaryStream& stream) const override { stream.writeSignedInt(containerId, nullptr, nullptr); }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto cidRes = stream.getSignedInt();
        if (!cidRes) return nonstd::make_unexpected(cidRes.error());
        containerId = *cidRes;
        return {};
    }
};

// Client -> Server: interact key (O) while holding a gun looking at an Ammo Storage block.
class AmmoStorageInteractPacket final : public ll::network::PacketBase<AmmoStorageInteractPacket> {
public:
    static constexpr uint                    PacketVersion{ammo_storage_detail::ProtocolRevision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool                    Optional{false};

    int32_t x = 0;
    int32_t y = 0;
    int32_t z = 0;

    AmmoStorageInteractPacket() = default;
    AmmoStorageInteractPacket(int32_t bx, int32_t by, int32_t bz) : x(bx), y(by), z(bz) {}

    void write(BinaryStream& stream) const override {
        stream.writeSignedInt(x, nullptr, nullptr);
        stream.writeSignedInt(y, nullptr, nullptr);
        stream.writeSignedInt(z, nullptr, nullptr);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto xRes = stream.getSignedInt();
        if (!xRes) return nonstd::make_unexpected(xRes.error());
        auto yRes = stream.getSignedInt();
        if (!yRes) return nonstd::make_unexpected(yRes.error());
        auto zRes = stream.getSignedInt();
        if (!zRes) return nonstd::make_unexpected(zRes.error());
        x = *xRes;
        y = *yRes;
        z = *zRes;
        return {};
    }
};

// Client -> Server: right-click an inventory or open container slot while holding tacz:ammo_box on cursor.
class AmmoBoxSlotActionPacket final : public ll::network::PacketBase<AmmoBoxSlotActionPacket> {
public:
    static constexpr uint                    PacketVersion{2};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool                    Optional{false};

    int32_t playerSlot    = -1;
    uint8_t containerEnum = 0; // 0 = player inventory slot; >0 = ContainerEnumName value

    AmmoBoxSlotActionPacket() = default;
    explicit AmmoBoxSlotActionPacket(int32_t slot, uint8_t contEnum = 0)
        : playerSlot(slot), containerEnum(contEnum) {}

    void write(BinaryStream& stream) const override {
        stream.writeSignedInt(playerSlot, nullptr, nullptr);
        stream.writeByte(containerEnum, nullptr, nullptr);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto slotRes = stream.getSignedInt();
        if (!slotRes) return nonstd::make_unexpected(slotRes.error());
        auto enumRes = stream.getByte();
        if (!enumRes) return nonstd::make_unexpected(enumRes.error());
        if (*enumRes == 0) {
            if (*slotRes < 0 || *slotRes >= 36) return ammo_storage_detail::badMessage();
        } else {
            if (*slotRes < 0 || *slotRes >= 128) return ammo_storage_detail::badMessage();
        }
        playerSlot    = *slotRes;
        containerEnum = *enumRes;
        return {};
    }
};

// Client -> Server: left-click (destroy) removal of an occupied slot on a pegboard or unlocked display case.
class DisplaySlotRemovePacket final : public ll::network::PacketBase<DisplaySlotRemovePacket> {
public:
    static constexpr uint                    PacketVersion{1};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool                    Optional{false};

    int32_t x         = 0;
    int32_t y         = 0;
    int32_t z         = 0;
    int32_t slot      = -1;
    bool    shiftHeld = false;

    DisplaySlotRemovePacket() = default;
    DisplaySlotRemovePacket(int32_t bx, int32_t by, int32_t bz, int32_t s, bool shift)
    : x(bx),
      y(by),
      z(bz),
      slot(s),
      shiftHeld(shift) {}

    void write(BinaryStream& stream) const override {
        stream.writeSignedInt(x, nullptr, nullptr);
        stream.writeSignedInt(y, nullptr, nullptr);
        stream.writeSignedInt(z, nullptr, nullptr);
        stream.writeSignedInt(slot, nullptr, nullptr);
        stream.writeBool(shiftHeld, nullptr, nullptr);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto xRes = stream.getSignedInt();
        if (!xRes) return nonstd::make_unexpected(xRes.error());
        auto yRes = stream.getSignedInt();
        if (!yRes) return nonstd::make_unexpected(yRes.error());
        auto zRes = stream.getSignedInt();
        if (!zRes) return nonstd::make_unexpected(zRes.error());
        auto slotRes = stream.getSignedInt();
        if (!slotRes) return nonstd::make_unexpected(slotRes.error());
        auto shiftRes = stream.getBool();
        if (!shiftRes) return nonstd::make_unexpected(shiftRes.error());
        if (*slotRes < 0 || *slotRes >= 32) return ammo_storage_detail::badMessage();
        x         = *xRes;
        y         = *yRes;
        z         = *zRes;
        slot      = *slotRes;
        shiftHeld = *shiftRes;
        return {};
    }
};

} // namespace tacz::net
