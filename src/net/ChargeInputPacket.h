#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace tacz::net {

// Input/active-gameplay edges only; amounts and shot eligibility are server-owned.
// Slot+GunId bind queued input to the server's currently selected stack.
class ChargeInputPacket final : public ll::network::PacketBase<ChargeInputPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    bool active = false;
    bool held = false;
    int64_t slot = -1;
    int64_t scope = 0;
    std::string gunId;
    ChargeInputPacket() = default;
    ChargeInputPacket(bool a, bool h, int s, std::string id, int64_t token) : active(a), held(h), slot(s), scope(token), gunId(std::move(id)) {}
    void write(BinaryStream& stream) const override {
        stream.writeBool(active, nullptr, nullptr);
        stream.writeBool(held, nullptr, nullptr);
        stream.writeSignedInt64(slot, nullptr, nullptr);
        stream.writeSignedInt64(scope, nullptr, nullptr);
        stream.writeString(gunId, nullptr, nullptr);
    }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto a = stream.getBool(); if (!a) return nonstd::make_unexpected(a.error());
        auto h = stream.getBool(); if (!h) return nonstd::make_unexpected(h.error());
        auto s = stream.getSignedInt64(); if (!s) return nonstd::make_unexpected(s.error());
        auto token = stream.getSignedInt64(); if (!token) return nonstd::make_unexpected(token.error());
        auto id = stream.getString(256); if (!id) return nonstd::make_unexpected(id.error());
        active = *a; held = *h; slot = *s; scope = *token; gunId = *id;
        return {};
    }
};

} // namespace tacz::net
