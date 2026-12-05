#pragma once
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <mutex>
#include "gun/CrawlObservability.h"

namespace tacz::debug::crawlprobe {
inline constexpr unsigned Players=64, InputLines=1024, StateLines=4000, ServerTicks=400, ClientFrames=4000;
struct Scope {
    uint64_t world=0, actor=0, client=0, sender=0, runtime=0;
    int dim=0, subId=-1;
    bool alive=false;
    bool operator==(Scope const&) const = default;
};
// Reserve 32 of the 128 lines for transitions. No pending sample queue can
// replay a retired life/revision. Control/summary lines share the same ceiling.
struct Rate {
    uint64_t second=UINT64_MAX;
    unsigned used=0;
    bool take(uint64_t ms,bool priority) {
        if (second!=ms/1000) { second=ms/1000; used=0; }
        if (used >= (priority ? 128u : 96u)) return false;
        ++used; return true;
    }
};
// Shared by integrated server and client as well as all observation phases.
// Never touched by disabled observation entries.
struct ProcessRate {
    inline static std::mutex mutex;
    inline static Rate rate;
    bool take(uint64_t ms,bool priority) {
        std::lock_guard lock(mutex); return rate.take(ms,priority);
    }
};
struct Counts { uint64_t attempted=0, emitted=0, suppressed=0, dropped=0; };
struct Window {
    Scope scope;
    uint64_t life=0, inputs=0, states=0;
    Counts counts;
    std::optional<uint64_t> lastState;
    bool active=false;
    // bind clears values, never replenishes the per-revision input quota.
    bool bind(Scope value,uint64_t nextLife) {
        if (scope==value) return false;
        scope=value; life=nextLife; lastState.reset(); active=value.alive;
        return true;
    }
    template<class Limiter> bool take(bool input,bool priority,uint64_t tick,uint64_t ms,Limiter& rate) {
        ++counts.attempted;
        if (!active || !scope.alive) { ++counts.dropped; return false; }
        if (!input && lastState==tick) { ++counts.suppressed; return false; }
        if (!input) lastState=tick;
        if (input && inputs>=InputLines) { ++counts.dropped; return false; }
        if (!input && states>=StateLines) { ++counts.dropped; return false; }
        if (!rate.take(ms,priority)) { ++counts.suppressed; return false; }
        if (input) ++inputs;
        else ++states;
        ++counts.emitted; return true;
    }
};
struct Budget {
    bool enabled=false, expired=false;
    uint64_t revision=0, sequence=0, life=0, age=0;
    std::optional<uint64_t> origin;
    gun::crawltrial::diagnostics::ClockWindow clock;
    ProcessRate rate;
    Counts totals;
    uint64_t summaryDropped=0;
    void reset(bool value) {
        enabled=value; expired=false; ++revision; age=0; origin.reset(); totals={}; clock={};
    }
    bool advanceTime(uint64_t ms) {
        if (!enabled || expired) return false;
        bool active=clock.advance(ms); expired=clock.expired; age=clock.age; return active;
    }
    bool advance(uint64_t tick,uint64_t limit) {
        if (!enabled || expired) return false;
        if (!origin) origin=tick;
        if (tick<*origin || tick-*origin>=limit) { expired=true; return false; }
        age=tick-*origin; return true;
    }
};
struct SampleGate {
    std::string previous;
    std::optional<uint64_t> lastTick;
    bool changed=false;
    bool sample(std::string const& value,uint64_t tick,uint64_t heartbeatTicks=4) {
        changed=previous!=value;
        previous=value;
        bool heartbeat=tick%heartbeatTicks==0 && lastTick!=tick;
        lastTick=tick;
        return changed || heartbeat;
    }
};
template<class Read> void observe(std::atomic<bool> const& enabled,Read&& read) {
    if (!enabled.load(std::memory_order_relaxed)) return;
    read();
}
inline std::string value(std::optional<uint64_t> v) { return v ? std::to_string(*v) : "unavailable"; }
} // namespace tacz::debug::crawlprobe
