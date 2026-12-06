#pragma once
#include <string_view>

namespace tacz::android {
// Exact 1.26.62.01 RC0 AArch64 instruction prefixes independently read from the
// reference image. These deliberately include relative branch encodings; they fail
// closed on another build. Both must uniquely match their RTTI-anchored vtable slots.
inline constexpr std::string_view kClientRegionSignature =
    "ff 43 01 d1 fd 7b 03 a9 f3 23 00 f9 fd c3 00 91 53 d0 3b d5 e8 03 00 aa "
    "e0 23 00 91 69 16 40 f9 01 01 09 91 a9 83 1f f8 52 c2 32 95 e0 23 00 91 "
    "51 c2 32 95 a0 01 00 36 e0 23 00 91 21 00 80 52 f2 d2 88 95 20 01 00 b4";
inline constexpr std::string_view kClientPlayerSignature =
    "ff 43 01 d1 fd 7b 03 a9 f3 23 00 f9 fd c3 00 91 53 d0 3b d5 e8 03 00 aa "
    "e0 23 00 91 69 16 40 f9 01 01 09 91 a9 83 1f f8 2d c2 32 95 e0 23 00 91 "
    "2c c2 32 95 a0 00 00 36 e0 23 00 91 21 00 80 52 f8 a2 4f 94 02 00 00 14";
} // namespace tacz::android
