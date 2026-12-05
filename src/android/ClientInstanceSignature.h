// Byte signature for ClientInstance::update in libminecraftpe.so
// 1.26.62.01_RC0 (AArch64, 342,231,392 bytes).
//
// Kept in its own header (no preloader dependency) so the host tests can pin
// it. The prologue at RVA 0x09b7b338 is
//
//     stp x28,x19,[sp,#-0x60]!   ; fc190fe8
//     stp x29,x30,[sp,#0x10]     ; a9017bfd
//     ...                        ; six more callee-saved pairs
//     add x29, sp, #0            ; 910043fd
//     sub sp, sp, #0x4c0         ; d11303ff
//     mrs x25, tpidr_el0         ; d53bd059   <- thread-local cache
//     ...                        ; 12 bytes of accessors
//     mov x20, x1                ; f403012a   (second bool argument)
//     mov x19, x0                ; f30300aa   (this)
//
// The 40-byte pattern below matched exactly once in the library's .text.

#pragma once

#include <string_view>

namespace tacz::android {

inline constexpr std::string_view kClientInstanceUpdateSignature =
        "e8 0f 19 fc fd 7b 01 a9 fc 6f 02 a9 fa 67 03 a9 f8 5f 04 a9 "
        "f6 57 05 a9 f4 4f 06 a9 fd 43 00 91 ff 03 13 d1 59 d0 3b d5 "
        "?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? f4 03 01 2a f3 03 00 aa";

} // namespace tacz::android
