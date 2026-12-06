# Android 1.26.62.01 engine analysis (AArch64)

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
at `0x138905a0` and `0x138905a8`. The beginning of this sequence is **not proven**
to be an ABI address point. A pointer in executable memory does not establish its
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
