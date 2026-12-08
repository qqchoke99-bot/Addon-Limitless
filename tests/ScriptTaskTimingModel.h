#pragma once

#include <array>
#include <functional>
#include <list>
#include <vector>
#include "gun/CycleTasks.h"

namespace taskmodel {
// Independent transcription of the read-only TACZ-1.2.0
// src/main/java/com/tacz/guns/util/CycleTaskHelper.java (no production code calls).
// GunTime epoch is fixed; clocks are deterministic milliseconds and never pause.
class JavaReference {
    struct Ticker {
        std::function<bool()> callback;
        float periodS, delayS, compensation = 0;
        int64_t timestamp;
        int cycles, count = 0;
        bool tick(int64_t now) {
            // Java 68-78: fixed epoch, initial immediate invocation, cycle limit.
            if (timestamp == -1) {
                timestamp = now;
                if (cycles > 0 && ++count > cycles) return false;
                return callback();
            }
            // Java 79-91: cumulative duration, timestamp intentionally unchanged
            // on delay subtraction; zero delay BEFORE subtracting it.
            float duration = (now-timestamp)/1000.f + compensation;
            if (delayS > 0) {
                if (delayS > duration) { delayS = delayS-duration; return true; }
                delayS = 0;
                duration = duration-delayS+periodS;
            }
            // Java 92-105: strict >, catch-up, count before callback.
            if (duration > periodS) {
                compensation = duration;
                timestamp = now;
                while (compensation > periodS) {
                    if (cycles > 0 && ++count > cycles) return false;
                    if (!callback()) return false;
                    compensation -= periodS;
                }
            }
            return true;
        }
    };
    std::list<Ticker> active, temporary;
    int64_t& now;
public:
    explicit JavaReference(int64_t& clock) : now(clock) {}
    void add(std::function<bool()> callback, int64_t delay, int64_t period, int cycles) {
        // Java 20-34,54-66. Unlike CycleTasks, Java has no 256 limit.
        Ticker ticker{std::move(callback), period/1000.f, delay>0 ? delay/1000.f : 0.f,
            0.f, delay>0 ? now : -1, cycles};
        if (delay>0 || ticker.tick(now)) active.push_back(std::move(ticker));
    }
    void tick() {
        // Java 36-41: TEMP.addAll(CYCLE); CYCLE.clear(); TEMP.removeIf;
        // CYCLE.addAll(TEMP); TEMP.clear(). Children enter active, not temporary.
        temporary.splice(temporary.end(), active);
        temporary.remove_if([&](Ticker& ticker) { return !ticker.tick(now); });
        active.splice(active.end(), temporary);
    }
};

// Shoot is at 1000+phase. Bedrock's next pump is 1050; Java allows START=1000
// (phase=0) and END=1000+endOffset, including coincident START/END at offset 0.
// All later ticks are 50ms apart. Creation at equality precedes that checkpoint.
inline std::vector<int64_t> run(bool java, int phase, int endOffset, std::vector<int> const& delays, bool nested, int mode=1, bool firstNextTick=false) {
    int64_t now=1000+phase, shoot=now;
    tacz::gun::CycleTasks bedrock([&] { return now; });
    JavaReference reference(now);
    std::vector<int64_t> result(delays.size(), -1);
    std::function<void(size_t)> add;
    add = [&](size_t i) {
        auto callback = [&,i] {
            result[i]=now-shoot;
            if (nested && i+1<delays.size()) add(i+1);
            return false;
        };
        if (java) reference.add(callback, delays[i], 0, 1);
        else bedrock.add(callback, delays[i], 0, 1, tacz::gun::CycleTasks::Kind::Async);
    };
    if (nested) add(0); else for (size_t i=0;i<delays.size();++i) add(i);
    for (int time=1000;time<6000;time+=50) {
        if (java) {
            if (mode==2 || firstNextTick) {
                if (time>shoot) {
                    now=time; reference.tick();
                    if(mode==2) {now=time+endOffset;reference.tick();}
                }
            } else {
                if (time>=shoot) { now=time; reference.tick(); }
                if (time+endOffset>=shoot) { now=time+endOffset; reference.tick(); }
            }
        } else {
            if (time>shoot) { now=time; bedrock.tick(); }
            if (mode==2 && time>shoot) { now=time+endOffset; bedrock.tick(); }
        }
    }
    return result;
}

inline std::vector<int64_t> burst(bool java, int phase, int endOffset, int period, int mode=2) {
    int64_t now=1000+phase, shoot=now;
    tacz::gun::CycleTasks bedrock([&] {return now;});
    JavaReference reference(now);
    std::vector<int64_t> result;
    auto callback=[&] {result.push_back(now-shoot);return true;};
    if(java) reference.add(callback,0,period,4);
    else bedrock.add(callback,0,period,4,tacz::gun::CycleTasks::Kind::Shot);
    for(int time=1000;time<4000;time+=50) {
        if(java) {
            if(time>shoot) {now=time;reference.tick();}
            if(time>shoot && mode==2) {now=time+endOffset;reference.tick();}
        } else if(time>shoot) {
            now=time;bedrock.tick();
            if(mode==2) {now=time+endOffset;bedrock.tick();}
        }
    }
    return result;
}
}
