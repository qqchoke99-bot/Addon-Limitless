#pragma once
#include <atomic>
#include <string>
#include <cstdint>
class Player;
class Level;
class PlayerAuthInputPacket;
class NetworkIdentifier;
namespace tacz::server::crawlprobe {
inline std::atomic<bool> enabled{false};
void setEnabled(bool);
std::string status();
void beginTick(Level&);
void tick(Player const&);
void received(Player const&,NetworkIdentifier const&,PlayerAuthInputPacket const&,uint64_t receiptTick);
void erase(Player const&);
void clear();
void installed(bool);
}
