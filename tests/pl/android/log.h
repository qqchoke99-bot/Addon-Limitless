#pragma once

// Host stand-in for <android/log.h>: the tests only need the level constants and the
// print entry point.
#include <cstdarg>

enum AndroidLogPriority {
    ANDROID_LOG_UNKNOWN = 0,
    ANDROID_LOG_DEFAULT,
    ANDROID_LOG_VERBOSE,
    ANDROID_LOG_DEBUG,
    ANDROID_LOG_INFO,
    ANDROID_LOG_WARN,
    ANDROID_LOG_ERROR,
};

extern "C" int __android_log_print(int priority, char const* tag, char const* format, ...);
