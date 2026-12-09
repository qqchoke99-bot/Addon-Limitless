#pragma once

// Optional Gun Smith Table packets: registering them does not force peers without
// workbench support to implement them. Receiving handlers live on their target sides.

#include <optional>
#include <string_view>

#include "gun/WorkbenchCraft.h"
#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace tacz::net {
namespace workbench_detail {
inline std::optional<std::string_view> bounded(ReadOnlyBinaryStream& stream, size_t maximum) {
    std::optional<std::string_view> bytes;
    if (!stream.mHasOverflowed && stream.mReadPointer <= stream.mView.size()) {
        auto remaining = stream.mView.substr(static_cast<size_t>(stream.mReadPointer));
        if (remaining.size() <= maximum) bytes = remaining;
    }
    stream.mReadPointer = stream.mView.size();
    return bytes;
}
} // namespace workbench_detail

// Server -> Client: opens the Gun Smith Table UI for the specified table block and position.
class WorkbenchOpenPacket final : public ll::network::PacketBase<WorkbenchOpenPacket> {
public:
    static constexpr uint                    PacketVersion{gun::workbench::ProtocolRevision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool                    Optional{true};

    std::optional<gun::workbench::wire::OpenMsg> message;

    WorkbenchOpenPacket() = default;
    explicit WorkbenchOpenPacket(gun::workbench::wire::OpenMsg msg) : message(std::move(msg)) {}

    void write(BinaryStream& stream) const override {
        if (message) {
            auto bytes = gun::workbench::wire::encodeOpen(*message);
            stream.write(bytes.data(), bytes.size());
        }
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        message.reset();
        if (auto bytes = workbench_detail::bounded(stream, gun::workbench::MaxPacketBytes)) {
            message = gun::workbench::wire::decodeOpen(*bytes);
        }
        return {};
    }
};

// Client -> Server: requests crafting one recipe at the currently opened workbench.
class WorkbenchCraftRequestPacket final : public ll::network::PacketBase<WorkbenchCraftRequestPacket> {
public:
    static constexpr uint                    PacketVersion{gun::workbench::ProtocolRevision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool                    Optional{true};

    std::optional<gun::workbench::wire::CraftRequestMsg> request;

    WorkbenchCraftRequestPacket() = default;
    explicit WorkbenchCraftRequestPacket(gun::workbench::wire::CraftRequestMsg req) : request(std::move(req)) {}

    void write(BinaryStream& stream) const override {
        if (request) {
            auto bytes = gun::workbench::wire::encodeCraftRequest(*request);
            stream.write(bytes.data(), bytes.size());
        }
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        request.reset();
        if (auto bytes = workbench_detail::bounded(stream, gun::workbench::MaxPacketBytes)) {
            request = gun::workbench::wire::decodeCraftRequest(*bytes);
        }
        return {};
    }
};

// Server -> Client: acknowledges a craft request and tells the client to refresh counts.
class WorkbenchCraftResultPacket final : public ll::network::PacketBase<WorkbenchCraftResultPacket> {
public:
    static constexpr uint                    PacketVersion{gun::workbench::ProtocolRevision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool                    Optional{true};

    std::optional<gun::workbench::wire::CraftResultMsg> result;

    WorkbenchCraftResultPacket() = default;
    explicit WorkbenchCraftResultPacket(gun::workbench::wire::CraftResultMsg res) : result(std::move(res)) {}

    void write(BinaryStream& stream) const override {
        if (result) {
            auto bytes = gun::workbench::wire::encodeCraftResult(*result);
            stream.write(bytes.data(), bytes.size());
        }
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        result.reset();
        if (auto bytes = workbench_detail::bounded(stream, gun::workbench::MaxPacketBytes)) {
            result = gun::workbench::wire::decodeCraftResult(*bytes);
        }
        return {};
    }
};

} // namespace tacz::net
