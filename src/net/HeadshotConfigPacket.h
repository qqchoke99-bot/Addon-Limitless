#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace tacz::net {

class HeadshotConfigPacket final : public ll::network::PacketBase<HeadshotConfigPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool                    Optional{true};

    std::vector<std::string> entries;

    HeadshotConfigPacket() = default;
    explicit HeadshotConfigPacket(std::vector<std::string> items) : entries(std::move(items)) {}

    void write(BinaryStream& stream) const override {
        uint32_t const count = static_cast<uint32_t>(entries.size());
        stream.writeUnsignedInt(count, nullptr, nullptr);
        for (auto const& entry : entries) {
            stream.writeString(entry, nullptr, nullptr);
        }
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        entries.clear();
        auto count = stream.getUnsignedInt();
        if (!count) return nonstd::make_unexpected(count.error());
        uint32_t const n = *count;
        if (n > 4096) return {};
        entries.reserve(n);
        for (uint32_t i = 0; i < n; ++i) {
            auto s = stream.getString(512);
            if (!s) return nonstd::make_unexpected(s.error());
            entries.push_back(std::move(*s));
        }
        return {};
    }
};

} // namespace tacz::net
