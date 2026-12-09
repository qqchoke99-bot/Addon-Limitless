#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace tacz::net {

class HudToastPacket final : public ll::network::PacketBase<HudToastPacket> {
public:
    static constexpr uint                    PacketVersion{1};
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool                    Optional{false};

    static constexpr size_t MaxArgs      = 8;
    static constexpr size_t MaxKeyBytes  = 256;
    static constexpr size_t MaxArgBytes  = 256;
    static constexpr size_t MaxAmmoBytes = 256;

    std::string              key;
    std::vector<std::string> args;
    std::string              ammoIdArg;
    int32_t                  durationMs = 2500;
    uint32_t                 colorRgb   = 0xFFFFFF;

    HudToastPacket() = default;
    HudToastPacket(
        std::string              toastKey,
        std::vector<std::string> toastArgs = {},
        std::string              ammoId    = {},
        int32_t                  duration  = 2500,
        uint32_t                 color     = 0xFFFFFF
    )
    : key(std::move(toastKey)),
      args(std::move(toastArgs)),
      ammoIdArg(std::move(ammoId)),
      durationMs(duration),
      colorRgb(color) {}

    void write(BinaryStream& stream) const override {
        stream.writeString(key, nullptr, nullptr);
        uint32_t const count = static_cast<uint32_t>(std::min(args.size(), MaxArgs));
        stream.writeUnsignedInt(count, nullptr, nullptr);
        for (uint32_t i = 0; i < count; ++i) {
            stream.writeString(args[i], nullptr, nullptr);
        }
        stream.writeString(ammoIdArg, nullptr, nullptr);
        stream.writeSignedInt(durationMs, nullptr, nullptr);
        stream.writeUnsignedInt(colorRgb, nullptr, nullptr);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        key.clear();
        args.clear();
        ammoIdArg.clear();
        durationMs = 2500;
        colorRgb   = 0xFFFFFF;

        auto k = stream.getString(MaxKeyBytes);
        if (!k) return nonstd::make_unexpected(k.error());

        auto count = stream.getUnsignedInt();
        if (!count) return nonstd::make_unexpected(count.error());
        if (*count > MaxArgs) {
            return nonstd::make_unexpected(
                Bedrock::ErrorInfo<std::error_code>{std::make_error_code(std::errc::bad_message)}
            );
        }

        std::vector<std::string> decodedArgs;
        decodedArgs.reserve(*count);
        for (uint32_t i = 0; i < *count; ++i) {
            auto arg = stream.getString(MaxArgBytes);
            if (!arg) return nonstd::make_unexpected(arg.error());
            decodedArgs.push_back(std::move(*arg));
        }

        auto ammo = stream.getString(MaxAmmoBytes);
        if (!ammo) return nonstd::make_unexpected(ammo.error());

        auto dur = stream.getSignedInt();
        if (!dur) return nonstd::make_unexpected(dur.error());

        auto col = stream.getUnsignedInt();
        if (!col) return nonstd::make_unexpected(col.error());

        key        = std::move(*k);
        args       = std::move(decodedArgs);
        ammoIdArg  = std::move(*ammo);
        durationMs = *dur;
        colorRgb   = *col & 0xFFFFFFu;
        return {};
    }
};

} // namespace tacz::net
