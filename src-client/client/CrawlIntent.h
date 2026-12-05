#pragma once
#include <cstdint>
#include "gun/CrawlObservability.h"
class Level;
namespace tacz::client::crawlintent {
void enable();
void disable();
bool active();
bool isOverrideActive();
void clear();
void onFocusLost();
void refresh();
void key(bool down,bool eligible,gun::crawltrial::diagnostics::Gates gates);
void tick(Level&,uint64_t completed);
} // namespace tacz::client::crawlintent
