#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <string_view>
#include <unordered_map>

namespace tacz::debug::invwatch {
struct Lifetime {
    std::atomic<bool> live=true;
    bool retire() noexcept { return live.exchange(false); }
};
inline uint64_t stableHash(std::string_view bytes) noexcept {
    uint64_t hash=14695981039346656037ull;
    for (unsigned char byte:bytes) { hash^=byte; hash*=1099511628211ull; }
    return hash;
}

struct WriteMark { char const* reason="none"; int slot=-1; void const* container=nullptr; unsigned depth=0; unsigned* notifications=nullptr; };
inline thread_local WriteMark writeMark;
using WriteObserver=void(*)(WriteMark const&,bool) noexcept;
inline std::atomic<WriteObserver> writeObserver=nullptr;
class ModWriteScope {
    WriteMark previous;
    unsigned notifications=0;
public:
    ModWriteScope(char const* reason,int slot,void const* container=nullptr) noexcept : previous(writeMark) {
        writeMark={reason,slot,container,previous.depth+1,&notifications};
        if (auto observer=writeObserver.load(std::memory_order_relaxed)) observer(writeMark,true);
    }
    ~ModWriteScope() noexcept {
        if (auto observer=writeObserver.load(std::memory_order_relaxed)) observer(writeMark,false);
        writeMark=previous;
    }
    ModWriteScope(ModWriteScope const&)=delete;
    ModWriteScope& operator=(ModWriteScope const&)=delete;
};

struct RateLimit {
    static constexpr unsigned LinesPerSecond=64;
    uint64_t second=0, suppressed=0;
    unsigned emitted=0;
    bool allow(uint64_t now) noexcept {
        if (second!=now) { second=now; emitted=0; }
        // Reserve one line for the previous window's suppression summary.
        if (emitted>=LinesPerSecond-1) { ++suppressed; return false; }
        ++emitted; return true;
    }
    uint64_t takeSuppressed() noexcept { auto count=suppressed; suppressed=0; return count; }
};

struct Revisions {
    static constexpr int Slots=256;
    std::array<uint64_t,Slots> values{};
    uint64_t unknown=0;
    uint64_t next(int slot) noexcept {
        auto& value=slot>=0 && slot<Slots ? values[slot] : unknown;
        if (value!=std::numeric_limits<uint64_t>::max()) ++value;
        return value;
    }
};

// Binding owns its listener and detaches while the container is alive. Stable
// heap addresses survive table rehash; fake bindings exercise this same owner.
template<class Key,class Binding> class Registry {
    std::unordered_map<Key,std::unique_ptr<Binding>> entries;
public:
    template<class Factory> Binding& attach(Key key,Factory&& factory) {
        auto found=entries.find(key);
        if (found!=entries.end()) return *found->second;
        auto binding=factory(); auto* result=binding.get();
        entries.emplace(key,std::move(binding)); return *result;
    }
    Binding* find(Key key) { auto it=entries.find(key); return it==entries.end() ? nullptr : it->second.get(); }
    void detach(Key key) { entries.erase(key); }
    void clear() { entries.clear(); }
    size_t size() const noexcept { return entries.size(); }
    template<class Fn> void each(Fn&& fn) { for (auto& [key,binding]:entries) fn(key,*binding); }
};
}
