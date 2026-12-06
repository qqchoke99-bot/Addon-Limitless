#pragma once
#include <string_view>

namespace tacz::android {
// Exact 1.26.62.01 RC0 prefix at the LocalPlayer slot 78 candidate. It is an
// image-specific diagnostic, not permission to call a method on a live actor.
inline constexpr std::string_view kPlayerCarriedItemSignature =
    "08 c8 42 f9 09 c1 42 39 89 00 00 34 60 ff 01 b0 00 40 1b 91 "
    "c0 03 5f d6 00 5d 40 f9 01 11 40 b9 09 00 40 f9 22 21 40 f9 40 00 1f d6";
} // namespace tacz::android
