#include "android/SessionInput.h"

namespace tacz::android {

TriggerState& liveInput() {
    static TriggerState state;
    return state;
}

} // namespace tacz::android
