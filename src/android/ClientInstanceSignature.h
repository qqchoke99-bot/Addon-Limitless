// Byte signature for ClientInstance::update in libminecraftpe.so
// 1.26.62.01_RC0 (AArch64, 342,231,392 bytes).
//
// Kept in its own header (no preloader dependency) so the host tests can pin
// it. The prologue at RVA 0x09b7b338 is
//
//     str d8, [sp, #-0x70]!
//     stp x29, x30, [sp, #0x10]
//     ...                        ; save callee-saved registers
//     add x29, sp, #0x10
//     sub sp, sp, #0x4c0
//     mrs x25, tpidr_el0
//     mov w21, w2                ; second bool argument
//     mov w20, w1                ; first bool argument
//     mov x19, x0                ; this
//
// The 60-byte pattern below matched exactly once in the library's .text.
// The normal epilogue returns a byte in w0; upstream declares bool update(bool, bool).

#pragma once

#include <string_view>

namespace tacz::android {

inline constexpr std::string_view kClientInstanceUpdateSignature =
        "e8 0f 19 fc fd 7b 01 a9 fc 6f 02 a9 fa 67 03 a9 f8 5f 04 a9 "
        "f6 57 05 a9 f4 4f 06 a9 fd 43 00 91 ff 03 13 d1 59 d0 3b d5 "
        "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? f4 03 01 2a f3 03 00 aa";

} // namespace tacz::android
