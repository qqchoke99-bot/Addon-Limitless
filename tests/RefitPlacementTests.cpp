#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include "model/Aiming.h"
#include "model/RefitPlacement.h"
#include "model/RefitView.h"

using namespace tacz;

namespace {
void matrixNear(glm::mat4 const& a, glm::mat4 const& b, float eps = 1e-4f) {
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r) CHECK(a[c][r] == doctest::Approx(b[c][r]).epsilon(eps).scale(1.f));
}
bool bitIdentical(glm::mat4 const& a, glm::mat4 const& b) { return std::memcmp(&a, &b, sizeof(glm::mat4)) == 0; }
glm::mat4 pose(glm::vec3 position, float yaw, float pitch = 0) {
    auto m = glm::translate(glm::mat4(1), position);
    m = glm::rotate(m, yaw, {0, 1, 0});
    return glm::rotate(m, pitch, {1, 0, 0});
}
float rotationAngle(glm::mat4 const& a, glm::mat4 const& b) {
    auto q = glm::inverse(glm::normalize(glm::quat_cast(glm::mat3(a)))) * glm::normalize(glm::quat_cast(glm::mat3(b)));
    return 2 * std::acos(std::min(1.f, std::abs(q.w)));
}
float translationDistance(glm::mat4 const& a, glm::mat4 const& b) { return glm::length(glm::vec3(a[3]) - glm::vec3(b[3])); }

model::RefitPlacementInput sample() {
    model::RefitPlacementInput in;
    in.idle = pose({.1f, -.2f, .3f}, .2f, -.1f);
    in.aim = pose({-.05f, -.35f, .6f}, -.1f, .05f);
    in.from = pose({.4f, .1f, -.5f}, 1.2f, .3f);
    in.to = pose({-.3f, .25f, .7f}, -.8f, -.4f);
    return in;
}
}

TEST_CASE("refit placement: opening 0 returns the input matrix bit for bit") {
    auto in = sample();
    auto placement = model::firstPersonAimTransform(in.idle, in.aim, .37f);
    for (float aim : {0.f, .37f, 1.f}) for (float transition : {0.f, .5f, 1.f}) {
        in.aimProgress = aim; in.transition = transition; in.opening = 0;
        CHECK(bitIdentical(model::refitPlacement(placement, in), placement));
    }
    in.opening = -0.f;
    CHECK(bitIdentical(model::refitPlacement(placement, in), placement));
    in.opening = std::nanf("");
    CHECK(bitIdentical(model::refitPlacement(placement, in), placement));
    CHECK(model::refitConstraintWeight(.6f, 0) == .6f);
}

TEST_CASE("refit placement: fully open at transition 1 is the target view") {
    auto in = sample();
    in.opening = 1; in.transition = 1;
    for (float aim : {0.f, .5f, 1.f}) {
        in.aimProgress = aim; // the aim contribution has weight 0 at full opening
        auto result = model::refitPlacement(glm::mat4(1), in);
        matrixNear(result, model::firstPersonWrap(in.to));
    }
    CHECK(model::refitConstraintWeight(1.f, 1.f) == doctest::Approx(0));
    CHECK(model::refitConstraintWeight(.5f, .5f) == doctest::Approx(.25f));
}

TEST_CASE("refit placement: at transition 0 the previous view is shown") {
    auto in = sample();
    in.opening = 1; in.transition = 0;
    matrixNear(model::refitPlacement(glm::mat4(1), in), model::firstPersonWrap(in.from));
}

TEST_CASE("refit placement: the blend from idle to the view is monotonic") {
    auto in = sample();
    in.transition = 1;
    float lastTranslation = 1e9f, lastRotation = 1e9f;
    auto target = model::firstPersonWrap(in.to);
    for (int i = 1; i <= 40; ++i) {
        in.opening = i / 40.f;
        auto result = model::refitPlacement(glm::mat4(1), in);
        float translation = translationDistance(result, target), rotation = rotationAngle(result, target);
        CHECK(translation <= lastTranslation + 1e-5f);
        CHECK(rotation <= lastRotation + 1e-5f);
        lastTranslation = translation; lastRotation = rotation;
    }
    CHECK(lastTranslation < 1e-4f);
    CHECK(lastRotation < 1e-3f);
}

TEST_CASE("refit placement: a barely opened view stays on the idle placement") {
    auto in = sample();
    in.aimProgress = 0; in.transition = 1;
    auto idle = model::firstPersonAimTransform(in.idle, in.aim, 0);
    in.opening = 1e-5f;
    matrixNear(model::refitPlacement(idle, in), idle, 1e-3f);
}

TEST_CASE("refit placement: the closed blend reproduces the existing aim placement") {
    auto in = sample();
    for (float aim : {0.f, .25f, .5f, 1.f}) {
        in.aimProgress = aim; in.opening = 0;
        matrixNear(model::firstPersonWrap(model::refitView(in)), model::firstPersonAimTransform(in.idle, in.aim, aim, in.path));
    }
    in.opening = 1;
    in.aimProgress = 0;
    auto hip = model::refitView(in);
    in.aimProgress = 1;
    matrixNear(model::refitView(in), hip); // the aim contribution has weight (1 - opening) = 0
}

TEST_CASE("refit placement: a missing view is the identity matrix, as in Java") {
    auto in = sample();
    in.from = in.to = glm::mat4(1);
    in.opening = 1; in.transition = 1;
    matrixNear(model::refitPlacement(glm::mat4(1), in), model::firstPersonWrap(glm::mat4(1)));
    in.opening = .5f;
    auto half = model::refitPlacement(glm::mat4(1), in);
    CHECK(std::isfinite(half[3][0]));
    CHECK(translationDistance(half, model::firstPersonWrap(glm::mat4(1))) > 0);
}

TEST_CASE("refit placement: matrix lerp mixes translation and slerps the relative rotation") {
    auto from = pose({1, 2, 3}, .2f), to = pose({3, -2, 1}, 1.4f);
    CHECK(bitIdentical(model::lerpViewMatrix(from, to, 0), from));
    matrixNear(model::lerpViewMatrix(from, to, 1), to);
    auto half = model::lerpViewMatrix(from, to, .5f);
    CHECK(half[3][0] == doctest::Approx(2)); CHECK(half[3][1] == doctest::Approx(0)); CHECK(half[3][2] == doctest::Approx(2));
    CHECK(rotationAngle(from, half) == doctest::Approx(.6f).epsilon(1e-3));
    CHECK(rotationAngle(half, to) == doctest::Approx(.6f).epsilon(1e-3));
    // Components are not lerped: the rotation block stays orthonormal.
    CHECK(glm::determinant(glm::mat3(half)) == doctest::Approx(1).epsilon(1e-4));
}

TEST_CASE("refit placement: view node names follow Java cacheRefitAttachmentViewPath") {
    CHECK(model::refitViewNode(model::refitview::None) == "refit_view");
    CHECK(model::refitViewNode(0) == "refit_scope_view");
    CHECK(model::refitViewNode(1) == "refit_muzzle_view");
    CHECK(model::refitViewNode(2) == "refit_stock_view");
    CHECK(model::refitViewNode(3) == "refit_grip_view");
    CHECK(model::refitViewNode(4) == "refit_laser_view");
    CHECK(model::refitViewNode(5) == "refit_extended_mag_view");
}

TEST_CASE("refit opening smoothing: Java REFIT_OPENING_DYNAMICS settles on the target and back") {
    model::AimDynamics dynamics(1.f, 1.2f, .5f);
    dynamics.reset(0);
    CHECK(dynamics.update(0, .016) == doctest::Approx(0));
    float value = 0, peak = 0;
    for (int i = 0; i < 200; ++i) { value = dynamics.update(1, .016); peak = std::max(peak, value); }
    CHECK(value == doctest::Approx(1).epsilon(.01));
    CHECK(peak < 1.5f);
    for (int i = 0; i < 400; ++i) value = dynamics.update(0, .016);
    CHECK(std::abs(value) < .01f);
    dynamics.reset(0);
    CHECK(dynamics.update(0, 0) == 0);
}
