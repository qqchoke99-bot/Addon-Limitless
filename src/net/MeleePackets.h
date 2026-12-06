#pragma once
#include "gun/MeleeProtocol.h"
#include "net/UnloadPackets.h"

namespace tacz::net {
class MeleeRequestPacket final : public ll::network::PacketBase<MeleeRequestPacket> {
public:
    static constexpr uint PacketVersion{gun::melee::Revision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool Optional{true};
    std::optional<gun::melee::Request> request;
    MeleeRequestPacket()=default;
    explicit MeleeRequestPacket(gun::melee::Request value):request(std::move(value)) {}
    void write(BinaryStream& stream) const override {
        if (request) { auto bytes=gun::melee::encode(*request); stream.write(bytes.data(),bytes.size()); }
    }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        request.reset();
        if (auto bytes=unload_detail::bounded(stream,gun::melee::MaxRequestBytes)) request=gun::melee::decodeRequest(*bytes);
        return {};
    }
};
class MeleeActionPacket final : public ll::network::PacketBase<MeleeActionPacket> {
public:
    static constexpr uint PacketVersion{gun::melee::Revision};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool Optional{true};
    std::optional<gun::melee::Result> result;
    MeleeActionPacket()=default;
    explicit MeleeActionPacket(gun::melee::Result value):result(std::move(value)) {}
    void write(BinaryStream& stream) const override {
        if (result) { auto bytes=gun::melee::encode(*result); stream.write(bytes.data(),bytes.size()); }
    }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        result.reset();
        if (auto bytes=unload_detail::bounded(stream,gun::melee::MaxActionBytes)) result=gun::melee::decodeResult(*bytes);
        return {};
    }
};
} // namespace tacz::net
