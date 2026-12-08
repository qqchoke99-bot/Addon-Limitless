#pragma once

// Host stand-in for pl/Input.hpp: the registration exists so the Android sources
// compile unchanged on the host.
#include <functional>

namespace pl::input {

struct TouchEvent {
    int   action{};
    int   pointerId{};
    float x{};
    float y{};
};

struct KeyEvent {
    int          keyCode{};
    unsigned int unicodeChar{};
    bool         isKeyDown{};
};

using TouchCallback = std::function<bool(TouchEvent const&)>;
using KeyCallback   = std::function<bool(KeyEvent const&)>;

void registerTouchCallback(TouchCallback callback);
void registerKeyCallback(KeyCallback callback);

} // namespace pl::input
