#pragma once
#include <functional>
#include "gun/MeleeProtocol.h"
#include "gun/MeleeDiagnostic.h"
class Level;
namespace tacz::server::melee {
struct Strike {
    int64_t attacker=0;
    gun::melee::Action action;
    gun::melee::Scope scope;
    uint64_t sequence=0, tick=0;
    unsigned diagnosticLines=0;
};
// Called after releasing shooter mutex. Validation is repeated before each target
// and after native motion callbacks; no Actor pointer survives hurt.
void resolve(Level& level,Strike const& strike,std::function<bool()> const& current);
} // namespace tacz::server::melee
