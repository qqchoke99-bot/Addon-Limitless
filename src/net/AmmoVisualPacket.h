#pragma once
#include "model/AmmoVisual.h"
#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace tacz::net {
class AmmoVisualPacket final:public ll::network::PacketBase<AmmoVisualPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    std::optional<model::ammo::Message> message;
    AmmoVisualPacket()=default;
    explicit AmmoVisualPacket(model::ammo::Message const& m):message(m) {}
    void write(BinaryStream& stream) const override {
        if (message) { auto bytes=model::ammo::encode(*message); stream.write(bytes.data(),bytes.size()); }
    }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        message.reset();
        if (!stream.mHasOverflowed && stream.mReadPointer<=stream.mView.size())
            message=model::ammo::decode(stream.mView.substr(size_t(stream.mReadPointer)));
        stream.mReadPointer=stream.mView.size(); return {};
    }
};
}
