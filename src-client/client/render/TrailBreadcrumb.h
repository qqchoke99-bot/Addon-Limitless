#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>
#include "model/TrailBreadcrumb.h"

namespace tacz::client::trailbreadcrumb {
bool initialize(std::filesystem::path const& dataDir) noexcept;
namespace enabled {
unsigned route() noexcept;
unsigned submit() noexcept;
unsigned captureAttempt() noexcept;
void bind(unsigned sample,uint32_t token) noexcept;
void effectName(std::string_view name) noexcept;
unsigned claim(uint32_t token,model::trailbreadcrumb::Phase phase) noexcept;
void write(unsigned sample,char const* stage,uint32_t token=0,std::string_view detail={}) noexcept;
}
inline unsigned route() noexcept { if constexpr (model::trailbreadcrumb::Detailed) return enabled::route(); return 0; }
inline unsigned submit() noexcept { if constexpr (model::trailbreadcrumb::Detailed) return enabled::submit(); return 0; }
inline unsigned captureAttempt() noexcept { if constexpr (model::trailbreadcrumb::Detailed) return enabled::captureAttempt(); return 0; }
inline void bind(unsigned sample,uint32_t token) noexcept { if constexpr (model::trailbreadcrumb::Detailed) enabled::bind(sample,token); }
inline void effectName(std::string_view name) noexcept { if constexpr (model::trailbreadcrumb::Detailed) enabled::effectName(name); }
bool armExperiment() noexcept;
void experiment(uint32_t token,char const* phase,std::string_view effect,bool captured=false,bool appended=false) noexcept;
inline unsigned claim(uint32_t token,model::trailbreadcrumb::Phase phase) noexcept {
    if constexpr (model::trailbreadcrumb::Detailed) return enabled::claim(token,phase); return 0;
}
// Failure-only synchronous record, once/epoch. Not a candidate/step breadcrumb.
void failure(uint64_t epoch,std::string_view reason) noexcept;
// Single completion record per preparation epoch, independent of submit window.
void prepared(uint64_t epoch,int64_t resourcesMs,int64_t mapMs,int64_t totalMs) noexcept;
} // namespace tacz::client::trailbreadcrumb

// Arguments live inside the discarded lambda body, not at a no-op function's
// call site. This is also used by tests to prove no formatting/writer invocation.
#define TACZ_TRAIL_WRITE(...) ::tacz::model::trailbreadcrumb::detail([&] { ::tacz::client::trailbreadcrumb::enabled::write(__VA_ARGS__); })
