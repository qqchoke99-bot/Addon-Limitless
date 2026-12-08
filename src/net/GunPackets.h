#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <system_error>
#include <utility>

#include "gun/SyncedShooterData.h"
#include "net/UnloadPackets.h"

#include "ll/api/network/packet/Packet.h"

#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

// Gun action packets, mirroring TACZ's ClientMessagePlayerShoot / ClientMessagePlayerFireSelect.
namespace tacz::net {

// ClientMessagePlayerAim: state only, never client-supplied progress/duration/inaccuracy.
class AimPacket final : public ll::network::PacketBase<AimPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    bool aiming = false;
    AimPacket() = default;
    explicit AimPacket(bool value) : aiming(value) {}
    void write(BinaryStream& stream) const override { stream.writeBool(aiming, nullptr, nullptr); }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto value = stream.getBool();
        if (!value) return nonstd::make_unexpected(value.error());
        aiming = *value;
        return {};
    }
};

// Bedrock transport counterpart of Java's vanilla STOP_SPRINTING command.
// Only held ShootKey.stopSprint intent, never sprint time, shot permission or gun data.
class ShootSprintPacket final : public ll::network::PacketBase<ShootSprintPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    bool held = false;
    ShootSprintPacket() = default;
    explicit ShootSprintPacket(bool value) : held(value) {}
    void write(BinaryStream& stream) const override { stream.writeBool(held, nullptr, nullptr); }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto value = stream.getBool();
        if (!value) return nonstd::make_unexpected(value.error());
        held = *value;
        return {};
    }
};

// Selection notification only. The server reads its own selected ItemStack and never trusts
// a client-supplied gun id, duration or clock. Tick/action observations are the fallback.
class DrawPacket final : public ll::network::PacketBase<DrawPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    void write(BinaryStream&) const override {}
    Bedrock::Result<void> read(ReadOnlyBinaryStream&) override { return {}; }
};

// Client -> server: the trigger was pulled. `timestamp` is the client's own clock in ms; the
// server compares it with the previous shot for the rate limit, as TACZ does.
class ShootPacket final : public ll::network::PacketBase<ShootPacket> {
public:
    static constexpr uint PacketVersion{1};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    int64_t timestamp = 0;
    uint64_t inputTick = 0; // last SENT auth input; diagnostic only
    int64_t chargeSequence = 0; // server-issued one-shot grant, zero for ordinary guns

    ShootPacket() = default;
    explicit ShootPacket(int64_t ts, uint64_t tick = 0, int64_t charge = 0) : timestamp(ts), inputTick(tick), chargeSequence(charge) {}

    void write(BinaryStream& stream) const override {
        stream.writeSignedInt64(timestamp, nullptr, nullptr);
        stream.writeUnsignedInt64(inputTick, nullptr, nullptr);
        stream.writeSignedInt64(chargeSequence, nullptr, nullptr);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto ts = stream.getSignedInt64();
        if (!ts) return nonstd::make_unexpected(ts.error());
        timestamp = *ts;
        auto tick = stream.getUnsignedInt64();
        if (!tick) return nonstd::make_unexpected(tick.error());
        inputTick = *tick;
        auto charge = stream.getSignedInt64();
        if (!charge) return nonstd::make_unexpected(charge.error());
        chargeSequence = *charge;
        return {};
    }
};

// Client -> server: switch to the gun's next fire mode.
class FireSelectPacket final : public ll::network::PacketBase<FireSelectPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    void                  write(BinaryStream&) const override {}
    Bedrock::Result<void> read(ReadOnlyBinaryStream&) override { return {}; }
};

// Client -> server: bolt intent only (ClientMessagePlayerBoltGun).
class BoltPacket final : public ll::network::PacketBase<BoltPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    void write(BinaryStream&) const override {}
    Bedrock::Result<void> read(ReadOnlyBinaryStream&) override { return {}; }
};

// Client -> server: start reloading (ClientMessagePlayerReloadGun).
class ReloadPacket final : public ll::network::PacketBase<ReloadPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    void                  write(BinaryStream&) const override {}
    Bedrock::Result<void> read(ReadOnlyBinaryStream&) override { return {}; }
};

// Client -> server: interrupt the reload (ClientMessagePlayerCancelReload).
class CancelReloadPacket final : public ll::network::PacketBase<CancelReloadPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    void                  write(BinaryStream&) const override {}
    Bedrock::Result<void> read(ReadOnlyBinaryStream&) override { return {}; }
};

// Client -> server: cycle installed scope zoom level (ClientMessagePlayerZoom).
class ZoomPacket final : public ll::network::PacketBase<ZoomPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    void                  write(BinaryStream&) const override {}
    Bedrock::Result<void> read(ReadOnlyBinaryStream&) override { return {}; }
};

// Server -> client: sync server-managed config & debug toggle (/tacz debug, /tacz config, UI).
class ServerConfigSyncPacket final : public ll::network::PacketBase<ServerConfigSyncPacket> {
public:
    static constexpr uint                    PacketVersion{2};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    bool                                     debugMode            = false;
    bool                                     canEditServerConfig  = false;
    std::string                              payloadJson;
    ServerConfigSyncPacket() = default;
    ServerConfigSyncPacket(bool debug, bool canEdit, std::string payload)
        : debugMode(debug), canEditServerConfig(canEdit), payloadJson(std::move(payload)) {}
    void write(BinaryStream& stream) const override {
        stream.writeBool(debugMode, nullptr, nullptr);
        stream.writeBool(canEditServerConfig, nullptr, nullptr);
        stream.writeString(payloadJson, nullptr, nullptr);
    }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto d = stream.getBool();
        if (!d) return nonstd::make_unexpected(d.error());
        auto e = stream.getBool();
        if (!e) return nonstd::make_unexpected(e.error());
        auto p = stream.getString(65536);
        if (!p) return nonstd::make_unexpected(p.error());
        debugMode           = *d;
        canEditServerConfig = *e;
        payloadJson         = std::move(*p);
        return {};
    }
};

// Client -> server: OP settings update request from the TaCZ Settings menu.
class ServerConfigUpdatePacket final : public ll::network::PacketBase<ServerConfigUpdatePacket> {
public:
    static constexpr uint                    PacketVersion{1};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool                    Optional{true};
    std::string                              payloadJson;
    ServerConfigUpdatePacket() = default;
    explicit ServerConfigUpdatePacket(std::string payload) : payloadJson(std::move(payload)) {}
    void write(BinaryStream& stream) const override { stream.writeString(payloadJson, nullptr, nullptr); }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto p = stream.getString(65536);
        if (!p) return nonstd::make_unexpected(p.error());
        payloadJson = std::move(*p);
        return {};
    }
};

// Server -> entity owner and trackers. Pure codec is shared by both variants/tests.
// Bounded raw payloads reach the handler for pure-codec validation; malformed
// payloads are dropped there, never exposed as partial entity state.
class SyncedShooterDataPacket final : public ll::network::PacketBase<SyncedShooterDataPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr uint PacketVersion{gun::sync::ProtocolRevision};
    std::string payload;
    gun::sync::DecodeError transportError = gun::sync::DecodeError::None;
    SyncedShooterDataPacket() = default;
    explicit SyncedShooterDataPacket(gun::sync::Message const& message) : payload(gun::sync::encode(message)) {}
    void write(BinaryStream& stream) const override { stream.write(payload.data(), payload.size()); }
    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        payload.clear();
        transportError = gun::sync::DecodeError::None;
        if (stream.mHasOverflowed || stream.mReadPointer > stream.mView.size()) {
            transportError = gun::sync::DecodeError::Truncated;
        } else {
            auto remaining = stream.mView.substr(static_cast<size_t>(stream.mReadPointer));
            if (remaining.size() > gun::sync::MaxPayloadSize) transportError = gun::sync::DecodeError::Oversize;
            else payload.assign(remaining);
        }
        stream.mReadPointer = stream.mView.size();
        return {};
    }
};

// Server -> nearby clients: third-person positioned gun sound (ServerMessageSound).
class ServerSoundPacket final : public ll::network::PacketBase<ServerSoundPacket> {
public:
    static constexpr uint                    PacketVersion{1};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool                    Optional{false};

    uint64_t    entityRuntimeId = 0;
    std::string gunId;
    std::string gunDisplayId;
    std::string soundName;
    float       volume   = 0.8f;
    float       pitch    = 1.0f;
    int32_t     distance = 64;
    float       x        = 0.f;
    float       y        = 0.f;
    float       z        = 0.f;

    ServerSoundPacket() = default;
    ServerSoundPacket(
        uint64_t    runtimeId,
        std::string gun,
        std::string display,
        std::string sound,
        float       vol,
        float       pit,
        int32_t     dist,
        float       px,
        float       py,
        float       pz
    )
    : entityRuntimeId(runtimeId),
      gunId(std::move(gun)),
      gunDisplayId(std::move(display)),
      soundName(std::move(sound)),
      volume(vol),
      pitch(pit),
      distance(dist),
      x(px),
      y(py),
      z(pz) {}

    void write(BinaryStream& stream) const override {
        stream.writeUnsignedInt64(entityRuntimeId, nullptr, nullptr);
        stream.writeString(gunId, nullptr, nullptr);
        stream.writeString(gunDisplayId, nullptr, nullptr);
        stream.writeString(soundName, nullptr, nullptr);
        stream.writeFloat(volume, nullptr, nullptr);
        stream.writeFloat(pitch, nullptr, nullptr);
        stream.writeSignedInt(distance, nullptr, nullptr);
        stream.writeFloat(x, nullptr, nullptr);
        stream.writeFloat(y, nullptr, nullptr);
        stream.writeFloat(z, nullptr, nullptr);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto bad = []() {
            return nonstd::make_unexpected(
                Bedrock::ErrorInfo<std::error_code>{std::make_error_code(std::errc::bad_message)}
            );
        };
        auto rid = stream.getUnsignedInt64();
        if (!rid) return nonstd::make_unexpected(rid.error());
        auto gId = stream.getString(256);
        if (!gId) return nonstd::make_unexpected(gId.error());
        auto dId = stream.getString(256);
        if (!dId) return nonstd::make_unexpected(dId.error());
        auto sName = stream.getString(128);
        if (!sName) return nonstd::make_unexpected(sName.error());
        auto vol = stream.getFloat();
        if (!vol) return nonstd::make_unexpected(vol.error());
        auto pit = stream.getFloat();
        if (!pit) return nonstd::make_unexpected(pit.error());
        auto dist = stream.getSignedInt();
        if (!dist) return nonstd::make_unexpected(dist.error());
        auto px = stream.getFloat();
        if (!px) return nonstd::make_unexpected(px.error());
        auto py = stream.getFloat();
        if (!py) return nonstd::make_unexpected(py.error());
        auto pz = stream.getFloat();
        if (!pz) return nonstd::make_unexpected(pz.error());
        if (!std::isfinite(*vol) || *vol < 0.f || !std::isfinite(*pit) || *pit < 0.f
            || *dist < 0 || *dist > 1024
            || !std::isfinite(*px) || !std::isfinite(*py) || !std::isfinite(*pz)) {
            return bad();
        }
        entityRuntimeId = *rid;
        gunId           = std::move(*gId);
        gunDisplayId    = std::move(*dId);
        soundName       = std::move(*sName);
        volume          = *vol;
        pitch           = *pit;
        distance        = *dist;
        x               = *px;
        y               = *py;
        z               = *pz;
        return {};
    }
};

// Client -> server: request full shooter sync snapshot for a remote player entering tracking range.
class RequestShooterSyncPacket final : public ll::network::PacketBase<RequestShooterSyncPacket> {
public:
    static constexpr uint                    PacketVersion{1};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Server};
    static constexpr bool                    Optional{false};

    uint64_t targetRuntimeId = 0;

    RequestShooterSyncPacket() = default;
    explicit RequestShooterSyncPacket(uint64_t runtimeId) : targetRuntimeId(runtimeId) {}

    void write(BinaryStream& stream) const override {
        stream.writeUnsignedInt64(targetRuntimeId, nullptr, nullptr);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto rid = stream.getUnsignedInt64();
        if (!rid) return nonstd::make_unexpected(rid.error());
        targetRuntimeId = *rid;
        return {};
    }
};

} // namespace tacz::net
