#pragma once
#include <atomic>
#include <cstdint>
#include <string>
class Level;
class IClientInstance;
class LocalPlayer;
class Packet;
class PacketSender;
struct MoveInputComponent;
struct RawMoveInputComponent;
struct ActorDataFlagComponent;
namespace tacz::client::crawlprobe {
inline std::atomic<bool> enabled{false};
void enable();
void disable();
void clear();
void tick(Level&,uint64_t completed);
void frame(IClientInstance&,LocalPlayer&,uint64_t world,uint64_t completed,int dim,bool alive);
void input(char const* phase,MoveInputComponent const&,ActorDataFlagComponent const&,RawMoveInputComponent const* raw=nullptr);
void packet(char const* phase,PacketSender const&,Packet const&);
void installed(bool input,bool raw,bool send);
std::string windowStatus();
}
