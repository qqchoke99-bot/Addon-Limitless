#include "android/SessionInput.h"

namespace tacz::android {

bool handleGunKey(TriggerState& input, int keyCode, bool down, bool holdToAim) {
    switch (keyCode) {
    case 30: input.setAimSource(2, down, holdToAim); return true; // B
    case 35: input.setFireSelectKey(down); return true;          // G
    case 46: input.setReloadKey(down); return true;              // R
    default: return false;
    }
}

TriggerState& liveInput() {
    static TriggerState state;
    return state;
}

} // namespace tacz::android
