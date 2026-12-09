#pragma once

#include <optional>

#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"
#include "model/HitboxDebug.h"

namespace tacz::net {

class BulletDebugHitPacket final : public ll::network::PacketBase<BulletDebugHitPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool                    Optional{true};

    std::optional<model::hitboxdebug::HitMessage> message;

    BulletDebugHitPacket() = default;
    explicit BulletDebugHitPacket(model::hitboxdebug::HitMessage const& m) : message(m) {}

    void write(BinaryStream& stream) const override {
        auto const bytes = message ? model::hitboxdebug::encodeHit(*message) : std::string{};
        stream.writeString(bytes, nullptr, nullptr);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        message.reset();
        auto raw = stream.getString(64);
        if (!raw) return nonstd::make_unexpected(raw.error());
        if (!raw->empty()) {
            message = model::hitboxdebug::decodeHit(*raw);
        }
        return {};
    }
};

} // namespace tacz::net
