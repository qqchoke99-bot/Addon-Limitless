#pragma once

#include "ll/api/network/packet/Packet.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"

namespace tacz::net {

class CrawlConfigPacket final : public ll::network::PacketBase<CrawlConfigPacket> {
public:
    static constexpr ll::network::PacketSide Side{ll::network::PacketSide::Client};
    static constexpr bool Optional{false};

    bool enableCrawl = true;
    bool enableCrawlWithoutGun = false;

    CrawlConfigPacket() = default;
    CrawlConfigPacket(bool crawl, bool withoutGun)
    : enableCrawl(crawl),
      enableCrawlWithoutGun(withoutGun) {}

    void write(BinaryStream& stream) const override {
        stream.writeBool(enableCrawl, nullptr, nullptr);
        stream.writeBool(enableCrawlWithoutGun, nullptr, nullptr);
    }

    Bedrock::Result<void> read(ReadOnlyBinaryStream& stream) override {
        auto crawl = stream.getBool();
        if (!crawl) return nonstd::make_unexpected(crawl.error());
        auto withoutGun = stream.getBool();
        if (!withoutGun) return nonstd::make_unexpected(withoutGun.error());
        enableCrawl = *crawl;
        enableCrawlWithoutGun = *withoutGun;
        return {};
    }
};

} // namespace tacz::net
