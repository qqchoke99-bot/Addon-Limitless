#pragma once
#include <cstdint>
#include "gun/UnloadIdentity.h"
class Player;
namespace tacz::server::invwatch {
void observeHold(Player& player,uint64_t generation);
void enable();
gun::unload::SlotStamp stamp(Player& player);
bool matches(Player& player,gun::unload::SlotStamp const& stamp);
void setEnabled(bool enabled);
void dump();
void disable();
}
