#pragma once
#include <string>
#include "gun/CrawlObservability.h"
class Level;
class Packet;
class PacketSender;
namespace tacz::client::crawltrial {
void clear();
void disableForIntent();
void refresh();
void key(bool down,bool eligible,gun::crawltrial::diagnostics::Gates gates);
void tick(Level&,uint64_t completed);
void inject(PacketSender const&,Packet&);
std::string fields(PacketSender const&,Packet const&);
}
