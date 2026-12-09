#include <doctest/doctest.h>
#include <stdexcept>
#include "android/ClientUpdateDispatch.h"
using namespace tacz::android;
namespace {
struct UpdateFixture { bool first = false, second = false, called = false, after = false; };
bool original(void* p, bool first, bool second) {
    auto& f = *static_cast<UpdateFixture*>(p);
    f.first = first; f.second = second; f.called = true;
    return first != second;
}
void after(void* p) { static_cast<UpdateFixture*>(p)->after = true; }
void throws(void*) { throw std::runtime_error("test"); }
}
TEST_CASE("client update dispatch forwards both arguments and preserves bool return") {
    UpdateFixture f;
    CHECK(dispatchClientUpdate(original, &f, true, false, after));
    CHECK(f.called);
    CHECK(f.first);
    CHECK_FALSE(f.second);
    CHECK(f.after);
    CHECK_FALSE(dispatchClientUpdate(original, &f, true, true, after));
}
TEST_CASE("client update dispatch cannot lose return value to a failing post-tick") {
    UpdateFixture f;
    CHECK(dispatchClientUpdate(original, &f, false, true, throws));
    CHECK(f.called);
    CHECK_FALSE(dispatchClientUpdate(nullptr, &f, true, false, after));
}
