#include "android/SessionInput.h"

namespace tacz::android {

bool handleGunKey(TriggerState& input, int keyCode, bool down, bool holdToAim) {
    switch (keyCode) {
    case 30: return input.setAimSource(2, down, holdToAim); // B
    case 35: return input.setFireSelectKey(down);          // G
    case 46: return input.setReloadKey(down);              // R
    default: return false;
    }
}

TriggerState& liveInput() {
    static TriggerState state(false);
    return state;
}

} // namespace tacz::android
