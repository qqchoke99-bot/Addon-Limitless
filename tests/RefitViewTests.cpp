#include <doctest/doctest.h>
#include "model/RefitView.h"

using namespace tacz::model::refitview;

namespace {
// Runs the controller for `ms` in steps of at most `step`, returning the last snapshot.
Snapshot run(Controller& c, int64_t& now, int64_t ms, int64_t step = 25) {
    Snapshot s = c.snapshot();
    for (int64_t done = 0; done < ms; done += step) { now += step; s = c.advance(now); }
    return s;
}
}

TEST_CASE("refit view starts closed and inactive") {
    Controller c;
    auto s = c.snapshot();
    CHECK_FALSE(s.active());
    CHECK(s.opening == doctest::Approx(0));
    CHECK(s.transition == doctest::Approx(1));
    CHECK(s.from == None);
    CHECK(s.to == None);
}

TEST_CASE("refit view opens over a quarter second and closes the same way") {
    Controller c;
    int64_t now = 1000;
    c.setOpen(true);
    CHECK(c.advance(now).opening == doctest::Approx(0)); // first call after idle is a zero step
    CHECK(run(c, now, 125).opening == doctest::Approx(0.5f));
    CHECK(run(c, now, 125).opening == doctest::Approx(1));
    CHECK(run(c, now, 400).opening == doctest::Approx(1));
    c.setOpen(false);
    CHECK(c.snapshot().active()); // still closing
    CHECK(run(c, now, 125).opening == doctest::Approx(0.5f));
    CHECK(run(c, now, 125).opening == doctest::Approx(0));
    CHECK_FALSE(c.snapshot().active());
}

TEST_CASE("refit view change is gated like Java") {
    Controller c;
    int64_t now = 0;
    c.setOpen(true);
    c.advance(now);
    CHECK_FALSE(c.changeView(3)); // not fully open yet
    run(c, now, 250);
    CHECK(c.changeView(3));
    auto s = c.snapshot();
    CHECK(s.from == None);
    CHECK(s.to == 3);
    CHECK(s.transition == doctest::Approx(0));
    CHECK_FALSE(c.changeView(1)); // still changing
    CHECK(run(c, now, 125).transition == doctest::Approx(0.5f));
    CHECK_FALSE(c.changeView(1));
    run(c, now, 125);
    CHECK(c.snapshot().transition == doctest::Approx(1));
    CHECK(c.changeView(None));
    s = c.snapshot();
    CHECK(s.from == 3);
    CHECK(s.to == None);
}

TEST_CASE("refit view rejects unknown view types") {
    Controller c;
    int64_t now = 0;
    c.setOpen(true);
    c.advance(now);
    run(c, now, 250);
    CHECK_FALSE(c.changeView(-2));
    CHECK_FALSE(c.changeView(SlotCount));
    CHECK(c.changeView(SlotCount - 1));
}

TEST_CASE("refit view keeps its view when reopened mid-close and resets after a full close") {
    Controller c;
    int64_t now = 0;
    c.setOpen(true);
    c.advance(now);
    run(c, now, 250);
    c.changeView(2);
    run(c, now, 250);
    c.setOpen(false);
    run(c, now, 75);
    CHECK(c.snapshot().opening > 0);
    c.setOpen(true);
    CHECK(c.snapshot().to == 2); // closing animation was interrupted; the view survives
    c.setOpen(false);
    run(c, now, 400);
    CHECK_FALSE(c.snapshot().active());
    CHECK(c.snapshot().to == None);
    c.setOpen(true);
    CHECK(c.snapshot().to == None);
    CHECK(c.snapshot().transition == doctest::Approx(1));
}

TEST_CASE("refit view advance is idempotent per timestamp and ignores time going backwards") {
    Controller c;
    c.setOpen(true);
    c.advance(1000);
    auto a = c.advance(1050);
    auto b = c.advance(1050);
    CHECK(a.opening == doctest::Approx(b.opening));
    auto earlier = c.advance(900);
    CHECK(earlier.opening == doctest::Approx(a.opening));
    auto later = c.advance(1100);
    CHECK(later.opening == doctest::Approx(0.4f)); // 100 ms total, not disturbed by the backwards call
}

TEST_CASE("refit view caps one step so a stalled frame cannot skip the animation") {
    Controller c;
    c.setOpen(true);
    c.advance(0);
    CHECK(c.advance(100000).opening == doctest::Approx(0.4f));
}

TEST_CASE("refit view easing") {
    CHECK(easeOutCubic(0) == doctest::Approx(0));
    CHECK(easeOutCubic(1) == doctest::Approx(1));
    CHECK(easeOutCubic(-1) == doctest::Approx(0));
    CHECK(easeOutCubic(2) == doctest::Approx(1));
    CHECK(easeOutCubic(0.5f) == doctest::Approx(0.875f));
    float previous = -1;
    for (int i = 0; i <= 20; ++i) { float v = easeOutCubic(i / 20.f); CHECK(v >= previous); previous = v; }
}

TEST_CASE("refit view reset and shared instance") {
    Controller c;
    c.setOpen(true);
    c.advance(0);
    c.advance(100);
    c.reset();
    CHECK_FALSE(c.snapshot().active());
    CHECK(&controller() == &controller());
}
