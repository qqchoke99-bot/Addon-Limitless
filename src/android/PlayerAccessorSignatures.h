#pragma once
#include <string_view>

namespace tacz::android {
// Exact 1.26.62.01 RC0 prefix at the LocalPlayer slot 78 candidate. It is an
// image-specific diagnostic, not permission to call a method on a live actor.
inline constexpr std::string_view kPlayerCarriedItemSignature =
    "08 c8 42 f9 09 c1 42 39 89 00 00 34 60 ff 01 b0 00 40 1b 91 "
    "c0 03 5f d6 00 5d 40 f9 01 11 40 b9 09 00 40 f9 22 21 40 f9 40 00 1f d6";
// 80-byte prefix from the separately corroborated ItemStackBase::getRawNameId
// candidate. Unique in the reference image, but C++ string ABI is unverified.
inline constexpr std::string_view kItemRawNameSignature =
    "fd 7b be a9 f4 4f 01 a9 fd 03 00 91 f3 03 08 aa 08 04 40 f9 7f 7e 00 a9 "
    "7f 0a 00 f9 08 02 00 b4 14 01 40 f9 d4 01 00 b4 e0 03 14 aa 69 ab 00 94 "
    "c0 00 00 b4 0a bc 06 94 e1 03 00 aa e0 03 13 aa 46 79 b9 94 06 00 00 14 "
    "e0 03 14 aa c3 8a 00 94";
} // namespace tacz::android
