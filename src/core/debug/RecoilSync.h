#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <optional>
#include <deque>
#include <utility>

namespace tacz::debug::recoilsync {
// SDK-free diagnostic accounting. Callers serialize State; disabled entry points
// check the atomic before looking up players, reading components or taking locks.
inline std::atomic<bool> enabled{false};
inline std::atomic<uint64_t> revision{0};
enum class Kind : unsigned { Motion, Correct, Move, Inventory, Auth, Call, Count };
inline constexpr unsigned PacketKinds = 4;
struct Rate {
    uint64_t second = UINT64_MAX;
    unsigned used = 0;
    bool take(uint64_t milliseconds, unsigned limit) {
        auto next = milliseconds / 1000;
        if (second != next) { second = next; used = 0; }
        if (used >= limit) return false;
        ++used; return true;
    }
};
struct Scope {
    uint64_t world = 0, actor = 0;
    int dimension = 0;
    bool alive = false;
    bool operator==(Scope const&) const = default;
};
struct Window {
    Scope scope;
    uint64_t start = 0, shot = 0, revision = 0;
    std::array<unsigned, static_cast<unsigned>(Kind::Count)> counts{}, lines{};
    unsigned suppressed = 0;
    std::optional<uint64_t> lastAuth;
    bool active = false;
};
struct PlayerBudget {
    unsigned pushes = 0;
    Window window;
};
template<class T, unsigned Limit> struct Queue {
    std::deque<T> entries;
    uint64_t dropped = 0;
    void push(T value) {
        if (entries.size() >= Limit) { ++dropped; return; }
        entries.push_back(std::move(value));
    }
};
class State {
public:
    static constexpr uint64_t Ticks = 400;
    static constexpr unsigned Pushes = 16, Lines = 256, Players = 64;
    std::map<int64_t, PlayerBudget> players;
    uint64_t revision = 0, serial = 0;
    bool enabled = false;
    Rate rate;
    void reset(bool value, uint64_t rev) {
        players.clear(); enabled = value; revision = rev; rate = {};
    }
    // Caller emits a summary before retire/reset. No Player pointer is retained.
    Window* current(int64_t key, Scope scope, uint64_t tick) {
        if (!enabled) return nullptr;
        auto it = players.find(key);
        if (it == players.end()) return nullptr;
        auto& w = it->second.window;
        return w.active && w.revision == revision && w.scope == scope && scope.alive
            && tick >= w.start && tick - w.start < Ticks ? &w : nullptr;
    }
    Window* arm(int64_t key, Scope scope, uint64_t tick) {
        if (!enabled || !scope.alive) return nullptr;
        if (!players.contains(key) && players.size() >= Players) return nullptr;
        auto& p = players[key];
        if (p.pushes >= Pushes) return nullptr;
        ++p.pushes;
        if (!current(key, scope, tick)) p.window = {scope, tick, 0, revision};
        p.window.active = true; p.window.shot = ++serial;
        return &p.window;
    }
    bool take(Window& w, Kind kind, uint64_t tick, uint64_t milliseconds) {
        if (!enabled || !w.active || w.revision != revision || tick < w.start || tick - w.start >= Ticks) return false;
        auto i = static_cast<unsigned>(kind);
        if (kind == Kind::Auth) {
            if (w.lastAuth == tick) return false;
            w.lastAuth = tick;
        }
        ++w.counts[i]; // observed at this hook, including samples suppressed below
        auto cap = kind == Kind::Auth ? unsigned(Ticks) : kind == Kind::Call ? Pushes : Lines;
        if (w.lines[i] >= cap || !rate.take(milliseconds, 128)) { ++w.suppressed; return false; }
        ++w.lines[i]; return true;
    }
};
// Two independent consumers of the SAME existing hook. Installation succeeds
// before claiming the first reference; a failed install leaves no false owner.
struct SendOwners {
    bool ammo = false, recoil = false, installed = false;
    unsigned references() const { return unsigned(ammo) + unsigned(recoil); }
    template<class Install, class Remove>
    bool set(bool ammoOwner, bool value, Install install, Remove remove) {
        auto& owner = ammoOwner ? ammo : recoil;
        if (owner == value) return true;
        if (value && !installed) { if (!install()) return false; installed = true; }
        owner = value;
        if (!references() && installed) { remove(); installed = false; }
        return true;
    }
};
class ClientBudget {
public:
    static constexpr unsigned Limit = 4000;
    bool enabled = false;
    uint64_t revision = 0, frame = 0, life = 0;
    Scope scope;
    unsigned remaining = 0, suppressed = 0;
    Rate rate;
    void set(bool value) {
        enabled = value; ++revision; frame = 0; remaining = value ? Limit : 0;
        suppressed = 0; rate = {};
    }
    bool bind(Scope value) {
        if (scope == value) return false;
        scope = value; ++life; frame = 0; remaining = enabled ? Limit : 0;
        suppressed = 0; rate = {}; return true;
    }
    bool sample(uint64_t milliseconds) {
        if (!enabled || !scope.world || !scope.alive) return false;
        ++frame;
        if (frame % 4 || !remaining) return false;
        if (!rate.take(milliseconds, 32)) { ++suppressed; return false; }
        --remaining; return true;
    }
};
} // namespace tacz::debug::recoilsync
