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
