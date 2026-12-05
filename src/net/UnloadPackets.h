#pragma once

// PacketBase automatically registers these protocol types, even without handlers.
// Both receiving handlers accompany the active entry. Keep this feature optional:
// packet registration alone must not require peers to implement the new action.
// The required shooter schema separately rejects incompatible revisions.

#include "gun/UnloadProtocol.h"
#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace tacz::net {
namespace unload_detail {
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
// Distinct C->S/S->C types for the integrated server's shared handler table.
// Auto-registered optional request, authorized only by a live server scope.
class UnloadRequestPacket final : public ll::network::PacketBase<UnloadRequestPacket> {
public:
    static constexpr uint PacketVersion{gun::unload::Revision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool Optional{true};
    std::optional<gun::unload::Request> request;
    UnloadRequestPacket() = default;
    explicit UnloadRequestPacket(gun::unload::Request value) : request(std::move(value)) {}
    void write(BinaryStream& stream) const override {
        if (request) { auto bytes = gun::unload::encode(*request); stream.write(bytes.data(), bytes.size()); }
    }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        request.reset();
        if (auto bytes = unload_detail::bounded(stream, gun::unload::MaxRequestBytes)) request = gun::unload::decodeRequest(*bytes);
        return {};
    }
};
// Auto-registered, optional result; the client handler must accompany the active entry.
class UnloadResultPacket final : public ll::network::PacketBase<UnloadResultPacket> {
public:
    static constexpr uint PacketVersion{gun::unload::Revision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool Optional{true};
    std::optional<gun::unload::Result> result;
    UnloadResultPacket() = default;
    explicit UnloadResultPacket(gun::unload::Result value) : result(std::move(value)) {}
    void write(BinaryStream& stream) const override {
        if (result) { auto bytes = gun::unload::encode(*result); stream.write(bytes.data(), bytes.size()); }
    }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        result.reset();
        if (auto bytes = unload_detail::bounded(stream, gun::unload::MaxResultBytes)) result = gun::unload::decodeResult(*bytes);
        return {};
    }
};
} // namespace tacz::net
