# Android 1.26.62.01 engine analysis (AArch64)

## Reference image recovered from the user's repository

The four `26_62_lib.zip.part000`–`part003` files in
[qqchoke99-bot/super-winner](https://github.com/qqchoke99-bot/super-winner),
commit `c2e871b79d37cdd88084829c564dd25fe32f49cb`, reconstruct a ZIP containing
`26_62_lib/libminecraftpe.so` and `libfmod.so`. The 342,231,392-byte Minecraft
library is an AArch64 ELF shared object with SHA-256
`4de40e1dcbbca6d4773af57fa6753afd991b95878bc5d51dcceaebf0d65283d8` and GNU
build ID `c60fa32908019eecae39ebfe7bac5755dc35cde2`. It is identical to the
reference image used for the analysis below. The filename is evidence of its
intended version, not independent proof that it matches the library loaded by a
particular device. Compare a device's installed library hash/build ID before
assuming an exact match. Do not commit the binaries to this repository.

On rechecking the recovered image, the ClientInstance primary-vtable script again
found a single address point `0x138904b0` with slots 30/31 at `0x9b7f63c` and
`0x9b7f6d0`; the LocalPlayer typeinfo and NBT candidate scripts also reproduced
the observations below. These are static findings, not device validation of the
calling conventions, lifetimes, or authoritative inventory transactions.

## Correction: ELF relocations are not vtable records

The earlier analysis in commits `b6a6ef2`, `ff39db4`, and `6556d42` misinterpreted
entries in `.rela.dyn` as 24-byte runtime vtable records. Those conclusions, including
claims about `0x403` being a vtable tag, token addresses, and slot numbers 14/15 as
verified accessors, are **withdrawn**. Host tests based on that invented layout cannot
validate the engine. The runtime resolver now fails closed.

ELF64 `Rela` entries have the format `{r_offset, r_info, r_addend}` (24 bytes).
`0x403` is the numeric type `R_AARCH64_RELATIVE`, not a slot tag. For example,
`readelf -rW libminecraftpe.so` reports:

```
0000000013890570  0000000000000403 R_AARCH64_RELATIVE  9b7b338
00000000138905a0  0000000000000403 R_AARCH64_RELATIVE  9b7f63c
00000000138905a8  0000000000000403 R_AARCH64_RELATIVE  9b7f6d0
```

The loader writes `base + addend` at `base + r_offset`. The three relevant words
in the file at those destinations are zero before relocation. A raw search in the
relocation section finds the *addend*, not an initialized runtime pointer.
Likewise, a data-page instruction decode does not establish that a runtime call
would execute `udf #0`; the loader's value and page permissions matter.

The relocated pointer sequence starting at `0x13890530` includes the signature
match `0x9b7b338` at `0x13890570` and the candidates `0x9b7f63c` and `0x9b7f6d0`
at `0x138905a0` and `0x138905a8`. This sequence starts inside a table rather
than at its ABI address point; the RTTI-anchored address point is described below. A pointer in executable memory does not establish its
receiver, semantics, calling convention, or ownership. The accessors therefore remain
disabled pending call-site and device verification.

## LocalPlayer candidate table

The relative relocation at `0x139f8508` points to the `11LocalPlayer` type name at
`0x2e3bc1b`; the typeinfo object is a candidate at `0x139f8500`. An apparent primary
Itanium ABI table has offset-to-top 0 at `0x139f74d0`, typeinfo at `0x139f74d8`, and
pointer slot 13 at `0x139f7548` to `0xfd8ed18`. That function loads three floats
through `[x0, #0x228]` and returns them in `s0`–`s2`. This does **not** establish
whether the coordinates are feet, eyes, or another vector, nor that a fixed eye height
is correct. Adjacent machine code is not automatically an adjacent vtable entry.
No position/rotation function is enabled on this evidence alone.

## Reproduce

```
readelf -rW libminecraftpe.so | grep 13890570
python3 scripts/re/findvtable.py libminecraftpe.so --find 0x9b7b338
python3 scripts/re/findvtable.py libminecraftpe.so --slots 0x13890530 24
python3 scripts/re/findvtable.py libminecraftpe.so 11LocalPlayer
```

The script handles `R_AARCH64_RELATIVE` addends for this image; it is not a general
ELF loader and does not resolve symbol-dependent `R_AARCH64_ABS64` relocations.

## Primary ClientInstance vtable: diagnostic evidence

An RTTI-anchored scan finds one candidate in the reference image. The primary header
at `0x138904a0` has offset-to-top zero and typeinfo `0x13891580` at `+8`. The latter's
name pointer resolves to the NUL-terminated RTTI name `14ClientInstance`. Its address
point is `0x138904b0`. The first 32 slots all relocate to executable code:

| Slot from address point | RVA | Observation |
|---|---:|---|
| 24 | `0x9b7b338` | Existing `ClientInstance::update` signature match |
| 30 | `0x9b7f63c` | Resolves a handle, then branches to `0xfd82e8c`; exact returned type unproven |
| 31 | `0x9b7f6d0` | Resolves a handle via `0xaf682f0`; pointer-like result, exact type/lifetime unproven |

These are **indices into a relocated pointer array**, not indices into `.rela.dyn`.
For slot 31, the callee `0xaf682f0` follows an ECS lookup and branches to `0xfdb4244`,
which returns a nullable pointer in `x0`. Another call at `0xb7a1554` passes its result
to a member-like call at `0xaf60670`. These facts do not by themselves establish the
C++ type or ownership contract. In particular, do not cache the returned pointer across
world/respawn ticks without proving its lifetime.

Reproduce offline:

```
python3 scripts/re/inspect_client_vtable.py libminecraftpe.so 0x9b7b338
```

`ClientVtableProbe` performs the corresponding mapping-guarded check at runtime,
reports zero or multiple matches instead of guessing, and does not invoke or publish
slots 30/31. The C++ probe was also tested offline using a private file mapping with
relative relocations applied (not a full dynamic linker):

```sh
g++ -O2 -std=c++20 -I src scripts/re/check_client_probe.cpp \
    src/android/ClientVtableProbe.cpp src/android/VtableTable.cpp -o /tmp/check_client_probe
/tmp/check_client_probe libminecraftpe.so
```

It has not yet been tested in the Android process or on a device.

### Independent indirect call site

The primary ClientInstance slot 33 (`0x9b7f744`) provides an additional indirect
call-site check. It loads `x9 = [x0]`, then `x9 = [x9, #0xf8]` and calls it with the
original receiver in `x0`. It checks the result in `x0` for null and, if non-null,
loads a virtual method at result-vtable offset `0x7a8`; the caller passes its own
hidden aggregate return pointer in `x8` to that next method. This supports slot 31
being a nullable pointer-returning virtual on the ClientInstance receiver. The
LocalPlayer primary vtable's slot 245 (`0x7a8 / 8`) is `0xaf68398`, which writes an
aggregate through `x8`, consistent with that call shape. This is useful corroboration,
not a proof that the result is always LocalPlayer or that a borrowed pointer remains
valid across ticks.

The Android tick hook also reports whether the live receiver's primary vptr matches
the diagnostic address point. It only reads the pointer and makes **no** candidate
method calls. A successful offline check does not predict what a device will report.


## Upstream corroboration and update ABI (2026-12-05)

The [Android LeviLauncher source](https://github.com/LiteLDev/LeviLauncher-Android/tree/b9999ae57a8383eea15ce0279d0e832b10c7c424)
loads the game's `libminecraftpe.so`; it is a launcher, not the Minecraft engine's
source code. [LeviLamina's generated IClientInstance declarations](https://github.com/LiteLDev/LeviLamina/blob/b6b6bbf005203eea9eace18ce3e5967970a6795d/src/client/common/mc/client/game/IClientInstance.h)
name adjacent `BlockSource* getRegion()` and `LocalPlayer* getLocalPlayer() const`
and declare `bool update(bool, bool)`. LeviLamina's declarations are useful
cross-platform evidence, not a guarantee that a different binary has the same ABI.

Independently, [BedrockTools' Android SDK](https://github.com/QYCottage/BedrockTools/blob/b1cc163d2dca781bb2044183d2c7a20e38d70cdf/include/bedrocktools/sdk/offsets/Core.hpp)
labels client slots 30 and 31 with those names, and player slot 78 as carried item.
Its [wildcard signatures](https://github.com/QYCottage/BedrockTools/blob/b1cc163d2dca781bb2044183d2c7a20e38d70cdf/src/sdk/memory/Signatures.cpp)
for update and local-player getter each match the target `.text` exactly once: at
`0x9b7b338` and `0x9b7f6d0`, respectively. Thus slot 30 is strongly indicated to
return a **BlockSource**, not a Level. Slot 31 is strongly indicated to return a
LocalPlayer, but the returned pointer's lifetime and the hook receiver's lifetime after
update are not established. Exact target-derived 72-byte prefixes for each candidate
are checked uniquely at runtime against the RTTI-anchored vtable. Even agreement
remains diagnostic only; the runtime does not publish or call either accessor.

The reference image SHA-256 is
`4de40e1dcbbca6d4773af57fa6753afd991b95878bc5d51dcceaebf0d65283d8`.
With a checkout of the pinned BedrockTools source, reproduce the independent scan:

```sh
python3 scripts/re/scan_upstream_signatures.py libminecraftpe.so \
    /path/to/BedrockTools/src/sdk/memory/Signatures.cpp
```

The target update prologue copies `w2` to `w21` and `w1` to `w20`. Its normal
return path reads a byte at `0x9b7b9a8`, moves it into `w0` at `0x9b7b9c4`,
and returns at `0x9b7b9e8`. This agrees with LeviLamina's bool return and two bool
arguments. The TaCZ detour now forwards both arguments and preserves that return
value after its post-update callback. BedrockTools' [one-bool pointer-return hook](https://github.com/QYCottage/BedrockTools/blob/b1cc163d2dca781bb2044183d2c7a20e38d70cdf/src/core/GameHooks.cpp)
is inconsistent with this evidence and must not be used as the ABI reference.
The change remains unvalidated on Android.

LocalPlayer slot 78 in this target points to `0x1020287c`: it reads a pointer at
`this+0x590`, checks a byte at `+0xb0`, and either returns a global pointer or
indirectly calls a method with a selected index from `+0x10`. This is consistent
with an inventory accessor but does not independently prove `ItemStack` layout,
identifier string ABI, lifetime, or actual held-item behavior; it is not enabled.


## ItemStack candidates: investigation only

The same pinned BedrockTools signature scan also finds one target `.text` hit each:
`ItemStackBaseGetRawNameId` at `0x10776198`, `ItemStackBaseGetDamageValue` at
`0x11a1a6c0`, and `ItemStackBaseLoadItem` at `0x10778784`. These names come from
upstream, not from debug symbols in this image. LeviLamina declares
[`std::string ItemStackBase::getRawNameId() const`](https://github.com/LiteLDev/LeviLamina/blob/b6b6bbf005203eea9eace18ce3e5967970a6795d/src/common/common/mc/world/item/ItemStackBase.h).
The target `0x10776198` prologue copies the AArch64 hidden result pointer from `x8`
to `x19`, initializes 24 result bytes, and reads through `[x0, #8]`; this is
consistent with an aggregate return, but is not proof of compatible `std::string`
layout, allocator, or ownership across independently built native libraries.
BedrockTools [compares vanilla raw names without a namespace](https://github.com/QYCottage/BedrockTools/blob/b1cc163d2dca781bb2044183d2c7a20e38d70cdf/src/modules/hud/armorhud.cpp),
so do not assume this API returns the fully qualified identifier required by
`HeldGunIdentityIndex`. No candidate is called until its result format, C++ ABI,
stack lifetime, and a safe inventory path are validated on the target device.


The bridge also performs a non-calling `11LocalPlayer` RTTI probe anchored by a
unique 44-byte target-image signature for slot 78. The offline relocated-image
C++ check locates address point `0x139f74e0`, typeinfo `0x139f8500`, and slot 78
`0x1020287c`. It validates every slot through 78 as executable and rejects
ambiguous matches. This does not obtain a live player, call the accessor, or prove
the return type and lifetime. On-device validation is still required.


### Candidate compound-tag read paths (offline only)

The independently scanned `ItemStackBase::_loadItem` candidate at `0x10778784`
passes its second argument to routines while supplying `Damage`, `Name`, and `id`
key strings. In that call site, `0x107787d0 -> 0x11ba2484` returns the short-valued
`Damage`; `0x107787f0 -> 0x11ba1ff4` appears to test presence for `Name`, followed
by `0x10778808 -> 0x11ba2874` fetching a string. `0x1077882c -> 0x11ba20b8`
appears to fetch a tag for `id` and the caller checks its type. These are inferences
from the target binary, not recovered debug symbols.

Nearby similarly shaped functions `0x11ba2388`, `0x11ba2484`, `0x11ba2580`, and
`0x11ba2778` respectively compare tag discriminants 1, 2, 3, and 5, then load byte,
short, int, and float values. They return zero for missing/wrong type, so values alone
cannot distinguish an absent field from a present zero. The presence and tag lookup
paths must be understood and type checked before they can be used safely. Returned
string/Tag ownership and lifetimes, exact `std::string_view` calling convention,
selected stack's user-data location, mutation methods, and authority remain unverified.
None of these functions is enabled in the Android bridge.

Reproduce the image-specific unique code-window and call-site checks (game library
not included):

```sh
python3 scripts/re/inspect_nbt_candidates.py /path/to/libminecraftpe.so
python3 -m unittest discover -s scripts/re/tests
```

The script first requires the documented exact target SHA-256; its unique 80-byte
windows are diagnostics, not portable signatures or permission to call these functions.


### Opt-in held-item experiment

The diagnostic can resolve the exact ClientInstance player getter, the unique
`LocalPlayer` RTTI/slot-78 carried-item anchor, and the exact 80-byte raw-name prefix.
Before making any call it compares live executable bytes to their signatures. During
the update hook it checks the live client/player vtables and verifies the observed
`player+0x590` inventory, selected hotbar slot, inventory container vtable slot 8,
and selected ItemStack/weak-item pointers using fault-resistant self-memory reads.
These checks do not establish object lifetime, exact C++ string ownership or ABI;
the experiment is opt-in, read-only, not yet validated on a device, and may fail or
crash. It does not turn on normal gun recognition or shooting. A partial/unqualified
raw item name is only a candidate, and NBT `GunId` is not inspected.

## Deeper item-flow and userdata analysis (offline)

The following observations were rechecked on the exact `super-winner` image by
`scripts/re/inspect_item_flow.py`. Addresses are RVAs for that image only.

### A real player call path connects carried item to raw-name candidate

The RTTI-anchored primary `LocalPlayer` address point `0x139f74e0` relocates slot
78 to `0x1020287c` and slot 192 to `0xaf6175c`. In the slot-192 function, the
entry receiver is saved in `x19` at `0xaf61788`. At `0xaf6188c` it loads that
receiver's vtable, calls byte offset `0x270` (slot 78), and passes the return in
`x0` directly to `0x10776198` at `0xaf618a0`, with a result object at `sp+0x10`
passed in `x8`. This is a materially stronger independent connection between
that virtual slot and the raw-name candidate than adjacent slot numbering alone.
It does **not** prove every live receiver is this primary LocalPlayer, that a
returned stack survives after the call, or that the value authorizes a write.

Slot 78's candidate implementation loads the inventory-like pointer at
`player+0x590`, reads a byte at `+0xb0`, returns a global address on one branch,
and otherwise calls virtual byte offset `0x40` on the object at `+0xb8`, passing
the integer at `+0x10`. That is consistent with selecting a stack, but the exact
semantics of the global fallback, selected-slot domain, thread and lifetime are
not established. The probe's `0..8` precheck is a conservative diagnostic
filter, not proof of the engine's complete slot domain.

### Two container implementations and a possible change path

RTTI and relocated primary tables identify `9Inventory` address point
`0x13d43160` (typeinfo `0x13d43c20`) and `17PlayerUIContainer` address point
`0x13d07750` (typeinfo `0x13d07b58`). Their slot-8 targets are respectively
`0x10084ffc` and `0x0fefc01c`. Both functions check the signed index, read a
pair of pointers at `this+0x140`, calculate an element count using the modular
inverse of 19 after dividing the pointer difference by 8, and return
`begin + index * 0x98` when in range. Both out-of-range branches return the same
global address `0x141ef6d0` used by the carried-item candidate's fallback. This
strongly supports an indexed array of 152-byte stack-like objects and a shared
sentinel; it does not establish the actual runtime class at `inventory+0xb8`,
or that a returned element remains valid across an inventory update.

The `Inventory` primary table's slot 13 points at the short thunk `0x101e583c`,
which passes `w3=0` and dispatches virtual byte offset `0x70` (slot 14). Slot 14
points at `0x101e584c`: it checks an index, obtains the old slot through virtual
slot 8, compares or copies stack-like objects, and, on a conditional path, calls
`0x1008b938` before another path calls `0x1008498c`. These are leads for an
engine-owned change/notification path, not proof of an atomic inventory
transaction, server authority, method signature, or ownership rules. The short
slot-13 thunk is *not* unique in `.text`; the script checks its exact bytes and
table anchor rather than using it as a unique signature. No writes are enabled.

### String result and allocator boundary

The raw-name candidate initializes 24 result bytes via `x8`, and both successful
branches call PLT entry `0x135d46f0`. Decoding its AArch64 PLT entry and matching
its `.rela.plt` `R_AARCH64_JUMP_SLOT` to `.dynsym` resolves that entry to
`std::__ndk1::basic_string<char, ...>::operator=(... const&)`. Independent call
site `0x90e30cc` allocates the output on the stack, inspects the low tag bit and
conditionally releases its heap storage. The string-assignment symbol is also
exported by the separately supplied launcher `libc++_shared.so`; the game declares
a DT_NEEDED on that soname. Actual runtime library identity/interposition, object
layout across the mod's static libc++ and the game's shared libc++, allocation
and deallocation compatibility, exceptions, and object lifetime still require
validation. A matching symbol or 24-byte object alone is not sufficient.

### Candidate stack user-data ownership path

The upstream generated `ItemStackBase` declaration lists `mItem` followed by
`std::unique_ptr<CompoundTag> mUserData`; this is cross-platform evidence, not a
layout guarantee. In the target, candidate `0x1076e614` reads a pointer through
its second argument, clears that source pointer, replaces the pointer at
`this+0x10`, and, if the previous value was non-null, invokes its vtable entry
at byte offset 8. It then calls `0x11ba2afc` with key `chargedItem` and length
11 against the new pointer. The latter tests a container-node discriminator
against 10 and returns either a node address or null. The separately identified
stack destructor at `0x1077f46c` clears `this+0x10` and similarly invokes its
vtable entry at byte offset 8. These observations strongly suggest an owned
compound-like userdata pointer and move-style transfer, not a safe borrowed
pointer or a trivial write. Full function behavior, exact parameter types,
postconditions, synchronization, class identity and return conventions remain
unverified; do not call it or write `this+0x10` directly.

The tag read candidates use a pointer and key pointer/length, but their exact
high-level signatures and lifetime rules remain to be established. Mutation and
inventory/network authority remain unsolved: even a correct read cannot safely
consume ammunition or synchronize multiplayer. The diagnostic held-item probe
is still opt-in, unsafe/unvalidated on a device, and does not enable gameplay.

Reproduce without compiling or running the supplied game library:

```sh
python3 scripts/re/inspect_item_flow.py /path/to/libminecraftpe.so
python3 -m unittest discover -s scripts/re/tests -v
```

The script requires the documented SHA-256, verifies unique code windows, branch
targets, relocation-derived vtable entries and the PLT import. A hash match is
only evidence for the offline image; compare the device's loaded image separately.

### Diagnostic name-copy change

The target raw-name function calls `0x107a0f68`, which loads `item+0x138`.
The non-null branch calls `0x109251f4`, which adds `0x88`, while the fallback
calls `0x10798cf0`, which adds `0xa8`; both branch to `0x134ef06c`, which adds
8. This suggests strings at `[item+0x138]+0x90` or `item+0xb0`. The opt-in
probe now checks the four exact live code windows and copies the observed
24-byte string representation through bounded safe reads, rather than invoking
the aggregate-returning name getter across libc++ boundaries. It still calls
the unvalidated player and carried-item getters. Receiver lifetime, races and
the string layout are not established on a device. It does not read or write NBT,
authorize gameplay or guarantee safety. No host tests were run for this build.
