#include <doctest/doctest.h>
#include <array>
#include <chrono>
#include <iostream>
#include "model/CampfireTrail.h"

namespace c=tacz::model::campfiretrail;
namespace {
using Clock=std::chrono::steady_clock;
// Observational CPU evidence, not a timing assertion or Minecraft/GPU benchmark.
// Each sample copies its fixture OUTSIDE the timer; production methods and their
// data-dependent results remain observable through the checked checksum.
template<class Work> void measure(char const* label,unsigned occupancy,c::Budget const& baseline,Work work) {
    constexpr unsigned samples=1000;
    std::vector<double> us; us.reserve(samples);
    uint64_t checksum=0;
    for (unsigned i=0;i<samples;++i) {
        auto budget=baseline;
        auto start=Clock::now();
        auto result=work(budget);
        auto end=Clock::now();
        checksum+=result;
        us.push_back(std::chrono::duration<double,std::micro>(end-start).count());
    }
    CHECK(checksum==uint64_t(samples)*occupancy);
    std::sort(us.begin(),us.end());
    double total=0; for (auto time:us) total+=time;
    std::cout << "[campfire budget CPU] " << label << " leases=" << occupancy << " samples=" << samples
        << " meanUs=" << total/samples << " medianUs=" << us[samples/2]
        << " p95Us=" << us[samples*95/100] << " maxUs=" << us.back()
        << " nativeMapAPIAndLocksExcluded=true\n";
}
}
TEST_CASE("campfire production vector budget cost at old and new bounds") {
    for (unsigned occupancy:{200u,c::Maximum}) { // historical baseline is intentionally 200
        c::Budget base;
        for (unsigned i=0;i<occupancy-10;++i) REQUIRE(base.reserveNative(1,50,100));
        std::array<uint32_t,10> tokens{};
        for (auto& token:tokens) { token=base.reserve(1,50,100); REQUIRE(token); }
        measure("advance+10ack",occupancy,base,[&](c::Budget& b) {
            bool valid=!b.advance(2,100);
            for (auto token:tokens) valid&=b.acknowledge(token);
            return valid ? b.size() : 0;
        });
        measure("advance+10ack+20pending+10pendingToken",occupancy,base,[&](c::Budget& b) {
            bool valid=!b.advance(2,100);
            for (auto token:tokens) {
                valid&=b.pending(); valid&=b.pendingToken(token); valid&=b.acknowledge(token);
                valid&=b.pending()==(token!=tokens.back());
            }
            return valid ? b.size() : 0;
        });
        c::Budget mixed;
        for (unsigned i=0;i<occupancy;++i) REQUIRE(mixed.reserveNative(1,50,i%2 ? 100 : 1));
        measure("advance-expire-alternating-half",occupancy,mixed,[&](c::Budget& b) {
            return !b.advance(4,200) ? b.size()*2 : 0;
        });
    }
}
