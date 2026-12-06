#include <doctest/doctest.h>
#include "model/CursorIconDiagnostics.h"
using tacz::model::CursorIconDiagnostics;

TEST_CASE("Cursor resolution logging deduplicates and stops at 16 states per world") {
    CursorIconDiagnostics samples;
    CHECK(samples.take(1,"same"));
    CHECK_FALSE(samples.take(1,"same"));
    int remaining=0;
    for (int n=0;n<1000;++n) remaining+=samples.take(1,std::to_string(n));
    CHECK(remaining==15);
    CHECK_FALSE(samples.take(1,"new"));
}
TEST_CASE("Cursor diagnostic values clear at world changes and explicit release") {
    CursorIconDiagnostics samples;
    CHECK_FALSE(samples.take(0,"key"));
    CHECK(samples.take(1,"key"));
    CHECK_FALSE(samples.take(1,"key"));
    CHECK(samples.take(2,"key"));
    CHECK_FALSE(samples.take(2,"key"));
    samples.clear();
    CHECK(samples.take(2,"key"));
}
