# Supplied Levi Launcher 1.7.2 native libraries

Static inspection only. The user supplied `Levi Launcher 1.7.2 Library.zip.txt`;
despite the extension it is a ZIP. It contains three AArch64 shared libraries:

| File | Size | SHA-256 |
| --- | ---: | --- |
| `libpreloader.so` | 15,332,704 | `27879afa43167230ca826a2b399ac993c8703136fb6b756460148f0146cd9db8` |
| `libc++_shared.so` | 1,253,544 | `cd61762848882a16c8244c964a6f396c0caa0b440588a210ce9cc4ab0e6d9f0c` |
| `libmaesdk.so` | 6,113,976 | `27a82fe4adb58f0710a14974856ba1d18cb9d101b9d7a92b6d0e9b46d8a2bc6a` |

The preloader GNU build ID is `082a08c06a6f12c4c446a67cf6d79740a1055404`.
The archive has no `libminecraftpe.so` and therefore does not establish any
Minecraft engine address, held-item ABI, installed launcher identity, or game
version. The binaries have not been executed, added to this repository, or
verified against a device's loaded libraries.

## Menu ABI mismatch: previously built artifacts are unsafe on this preloader

`readelf -SW` shows debug information, and inspecting DWARF in the supplied
preloader yields the following `pl::modmenu` layouts:

- `ConfigEntry`: 152 bytes; fields end with `dependsOn` at offset 128.
- `ModuleInfo`: 272 bytes; `configs` at 104, `onToggle` at 128,
  `onConfigChanged` at 176, **`onKeybind` at 224**.
- `ButtonInfo`: 272 bytes; `onEvent` at offset 224.

TaCZ had pinned preloader SDK tag `0.2.3` (`92a5b2d...`), whose `ModuleInfo`
ends after `onConfigChanged` and has **no** `onKeybind`. With the supplied
AArch64 libc++ layout that object is 224 bytes. The exported symbol name
`pl::modmenu::registerModule(ModuleInfo const&)` does not encode the structure
size. Symbol presence alone therefore does not demonstrate ABI compatibility.

Disassembly of the supplied preloader's exported `registerModule` shows an
access at `0x78bb0` to `[x19, #0x100]`, followed by `add x0, x19, #0xe0` at
`0x78bb8`; DWARF line information associates the latter with
`ModMenuBridge.cpp:588`, corresponding to copying `info.onKeybind` in the
inspected upstream source. This reads the appended `std::function` beyond a
0.2.3-sized object. The result is undefined behavior and may crash or corrupt
memory; it is an independent possible contributor to the missing menu, not a
proven explanation of any particular device symptom.

**Do not assume earlier TaCZ levipacks are safe with this preloader.** They were
compiled with SDK 0.2.3. The unbuilt source now pins upstream SDK commit
`cc08b40a31471d3e2dedb267f5f17b28da2b0604`, whose public `ModuleInfo` includes
the appended field, and asserts the observed Android AArch64 struct sizes and
field offset at compile time. This only addresses this identified layout issue;
it does not establish full C++ ABI compatibility, SDK behavior on other launcher
versions, or successful runtime operation. Building and device testing are still
needed. No claim is made that the supplied binary is exactly that commit.

## Other observations

The supplied preloader exports the module/button register/unregister, physical-key
callback, native mod current and memory-hook functions used by TaCZ. It contains
the same owner-mismatch and duplicate-registration error messages seen in the
0.2.3 source, supporting the relevance of that investigation but not proving an
actual registration failure or identical implementation. The preloader also
contains a `ScopedModMenuOwner` symbol. Its input API exports registration but no
corresponding key-unregister function; callback lifetime still needs real-device
validation. The presence of these symbols is not proof that callbacks, struct
ownership, C++ runtimes, or the mod's lifecycle are safe on the device.

For reproducible inspection, `readelf -h -n -d` checks ELF properties and build
IDs, `nm -D --defined-only | c++filt` lists exports, and DWARF readers such as
`pyelftools` can extract member sizes and offsets. Compare against the pinned
header and independently review disassembly/line information before changing a
runtime ABI assumption. Do not run supplied native code on the host.

Additional DWARF observations for the lifecycle/input surface: `ModInfo` is 240
bytes (`modRootPath` at 216), `ModContext` is 256 bytes (`mInfo` at 8,
`mLogger` at 248), `ModRegistration` is 40 bytes (instance plus four function
pointers), and `KeyEvent` is 12 bytes (`isKeyDown` at 8). The inspected 0.2.3
and pinned headers do not differ in `Mod.hpp`; the input event is also unchanged.
Android AArch64 compile-time size guards now cover these structures. Sizes alone
do not prove member offsets, allocator compatibility, callback lifetime, or
runtime behavior; the extra observed offsets are recorded for future comparison.
