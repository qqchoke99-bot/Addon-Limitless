#pragma once
#include <cstdint>
#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace tacz::net {
class CrawlIntentPacket final : public ll::network::PacketBase<CrawlIntentPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool Optional{true};
    bool desired=false;
    int64_t sequence=0;
    CrawlIntentPacket()=default;
    CrawlIntentPacket(bool value,int64_t seq):desired(value),sequence(seq) {}
    void write(BinaryStream& stream) const override {
        stream.writeBool(desired,nullptr,nullptr);
        stream.writeSignedInt64(sequence,nullptr,nullptr);
    }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto value=stream.getBool(); if (!value) return nonstd::make_unexpected(value.error());
        auto seq=stream.getSignedInt64(); if (!seq) return nonstd::make_unexpected(seq.error());
        desired=*value; sequence=*seq; return {};
    }
};
} // namespace tacz::net
