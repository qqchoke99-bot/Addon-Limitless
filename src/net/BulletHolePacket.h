#pragma once
#include "model/BulletHole.h"
#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace tacz::net {
class BulletHolePacket final:public ll::network::PacketBase<BulletHolePacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    std::optional<model::hole::Message> message;
    BulletHolePacket()=default;
    explicit BulletHolePacket(model::hole::Message const& m):message(m) {}
    void write(BinaryStream& s) const override {
        if (message) { auto bytes=model::hole::encode(*message); s.write(bytes.data(),bytes.size()); }
    }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& s) override {
        message.reset();
        if (!s.mHasOverflowed && s.mReadPointer<=s.mView.size())
            message=model::hole::decode(s.mView.substr(size_t(s.mReadPointer)));
        s.mReadPointer=s.mView.size(); return {};
    }
};
} // namespace tacz::net
