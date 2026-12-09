#pragma once

// Optional pair, like UnloadPackets.h: registering the types must not force a peer that lacks
// the refit screen to implement them. The receiving handlers accompany the active entry.

#include "gun/RefitProtocol.h"
#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace tacz::net {
namespace refit_detail {
inline std::optional<std::string_view> bounded(ReadOnlyBinaryStream& stream, size_t maximum) {
    std::optional<std::string_view> bytes;
    if (!stream.mHasOverflowed && stream.mReadPointer <= stream.mView.size()) {
        auto remaining = stream.mView.substr(static_cast<size_t>(stream.mReadPointer));
        if (remaining.size() <= maximum) bytes = remaining;
    }
    stream.mReadPointer = stream.mView.size();
    return bytes;
}
}

class RefitRequestPacket final : public ll::network::PacketBase<RefitRequestPacket> {
public:
    static constexpr uint PacketVersion{gun::refit::Revision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool Optional{true};
    std::optional<gun::refit::Request> request;
    std::optional<gun::refit::Rejected> rejected; // readable header, unknown kind or malformed body: answered with Error
    RefitRequestPacket() = default;
    explicit RefitRequestPacket(gun::refit::Request value) : request(std::move(value)) {}
    void write(BinaryStream& stream) const override {
        if (request) { auto bytes = gun::refit::encode(*request); stream.write(bytes.data(), bytes.size()); }
    }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        request.reset();
        rejected.reset();
        if (auto bytes = refit_detail::bounded(stream, gun::refit::MaxRequestBytes)) {
            auto decoded = gun::refit::decode(*bytes);
            request = std::move(decoded.request);
            rejected = decoded.rejected;
        }
        return {};
    }
};

class RefitResultPacket final : public ll::network::PacketBase<RefitResultPacket> {
public:
    static constexpr uint PacketVersion{gun::refit::Revision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool Optional{true};
    std::optional<gun::refit::Result> result;
    RefitResultPacket() = default;
    explicit RefitResultPacket(gun::refit::Result value) : result(std::move(value)) {}
    void write(BinaryStream& stream) const override {
        if (result) { auto bytes = gun::refit::encode(*result); stream.write(bytes.data(), bytes.size()); }
    }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        result.reset();
        if (auto bytes = refit_detail::bounded(stream, gun::refit::ResultBytes)) result = gun::refit::decodeResult(*bytes);
        return {};
    }
};
} // namespace tacz::net
