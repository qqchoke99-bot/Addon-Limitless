#pragma once
#include <cstdint>
#include "gun/CrawlIntent.h"
class Level;
class Player;
namespace tacz::server::crawlintent {
void enable();
void disable();
void tick(Level&);
void observeJump(int64_t uniqueId, bool jump);
void erase(Player&, bool disconnect = false);
void clear();
gun::crawlintent::Config config();
void setCrawlPolicy(bool enableCrawl, bool enableCrawlWithoutGun);
#ifdef TACZ_CLIENT
void setClientCrawlOverride(uint32_t registryId, uint32_t entityId, bool active);
#endif
} // namespace tacz::server::crawlintent
