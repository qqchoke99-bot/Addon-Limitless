#pragma once

#include <cstdint>

#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace tacz::net {

// Server -> Client broadcast on /tacz reload (Java CommonAssetsManager::OnDatapackSync parity).
// Tells connected clients to reload their local gunpacks/ folder and refresh client caches.
class ReloadGunPacksPacket final : public ll::network::PacketBase<ReloadGunPacksPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool Optional{true};
    uint64_t sequence = 0;

    ReloadGunPacksPacket() = default;
    explicit ReloadGunPacksPacket(uint64_t seq) : sequence(seq) {}

    void write(BinaryStream& stream) const override {
        stream.writeUnsignedVarInt64(sequence, nullptr, nullptr);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto seq = stream.getUnsignedVarInt64();
        if (!seq) return nonstd::make_unexpected(seq.error());
        sequence = *seq;
        return {};
    }
};

} // namespace tacz::net
