# 1.26.62.01_RC0 engine layout (AArch64)

Everything here was derived from `libminecraftpe.so` (342,231,392 bytes, the copy shipped
in `qqchoke99-bot/super-winner`) and is reproducible with `scripts/re/findvtable.py`.

## The vtable format is NOT a bare pointer array

This is the single most important fact, and it invalidates the assumption the first
version of `ClientInstance.cpp` was written on.

Each virtual slot in this build is a **24-byte record**:

```
struct SlotRecord {
    void*    fn;      // the function (a relocated pointer into .text)
    void*    token;   // address in .data.rel.ro that receives `fn` at load time
    uint64_t tag;     // 0x403 on every slot record
};
```

`token` is the address point the engine hands out; after relocation that location holds
`fn`. So:

- the file image at `token` is **`0`** (the addend lives in `.rela.dyn`);
- the file image at the record's `fn` word is the function address (a relocated addend).

Ground truth for the layout is `update` at file `0xe66fc8`: it is the first word of the
record at `0xe66fb0`, whose third word is `0x403`.

## Why the old code was broken

`resolveClientInstanceVtable` scanned the raw file for a word equal to the resolved
`update` address. That word is at file `0xe66fc8`, which is the first word of the record at `0xe66fb0`
(`tag == 0x403`) — record index **7** counting from the table start `0xe66f08`, i.e.
**slot 8** if slot 0 begins at `0xe66f08`'s record. Treating it as "slot 24 of a pointer
array" then produced:

| code believed | actually read | what it is |
|---|---|---|
| `getRegion` = slot 30 | `0x9b7f6cc` | `ret` — a one-instruction stub (slot 13's tail), a harmless no-op, so the mistake went unnoticed |
| `getLocalPlayer` = slot 31 | `0x13890588` | `.data.rel.ro` token, word value **`0`** |

Calling the second one jumps into a data page whose contents decode as `udf #0`
(`00 00 00 00`): an immediate SIGILL in the game process. This is the class of bug that
turns "the gun does not shoot" into "the game crashes", so it is fixed before anything
else.

## The real slot table

Records start at `.data.rel.ro` file `0xe66f08` (the first record's token is
`0x13890538`), stride 24:

| index | function (RVA) | notes |
|---|---|---|
| 0 | `0x9b79fe8` |  |
| 1 | `0x9b7ae7c` |  |
| 2 | `0x9b7ae84` |  |
| 3 | `0x9b7aedc` |  |
| 4 | `0x9b7af14` |  |
| 5 | `0x9b7af58` |  |
| 6 | `0x9b7b0c4` |  |
| 7 | `0x9b7b13c` |  |
| 8 | `0x9b7b338` | **`ClientInstance::update(bool,bool)`** — confirmed twice: the unique 40-byte prologue signature, and this record |
| 9 | `0x9b7b0c8` |  |
| 10 | `0x9b7f6cc` | a bare `ret` thunk |
| 11 | `0x9b7fb30` |  |
| 12 | `0x9b7bed8` |  |
| 13 | `0x9b7ebe8` |  |
| 14 | `0x9b7f63c` | weakref at `this+0x240`, returns it — the level accessor |
| 15 | `0x9b7f6d0` | weakref at `this+0x240`, then `slot 0x10` of it, flag 1 — the player accessor |
| 16 | `0x9b7f740` |  |
| 17 | `0x9b7f744` |  |
| 18 | `0x9b7f790` |  |
| 19 | `0x9b7f920` |  |
| 20 | `0x9b8a26c` |  |
| 21 | `0x9b7fb48` |  |
| 22 | `0x9b864ec` |  |
| 23 | `0x9b86584` |  |

Which record is the C++ virtual slot for a given accessor is a separate question from
where the function lives; the addresses above are what the loader writes into the table,
and that is what the port must read. What matters for the port is that
`update` is record **8** — not 24 — so every hard-coded index in the old code was off.

## `LocalPlayer`'s vtable is a plain pointer array

A second, unrelated layout — which is why "the vtable format" has to be described per
class, not per binary:

```
[offset-to-top = 0][&typeinfo][slot 0][slot 1]...
```

Found through the typeinfo (`11LocalPlayer`), whose name pointer is an
`R_AARCH64_ABS64` relocation (type 257) — easy to miss, because the value is already in the
file and no addend exists. `scripts/re/engine.py` now includes both relocation kinds.

Table: file `0x139f74d0` (`.data.rel.ro`), typeinfo word at `+8`. Useful members, all
identified by disassembly rather than by name:

Slot 0 is the word just after the typeinfo pointer (`0x139f74e0`); the table runs 247
slots. The useful members:

| slot | function | what it is |
|---|---|---|
| 13 | `0xfd8ed18` | reads `x8 = [this+0x228]`, returns `s0,s1,s2 = x8[0..2]` — a **position getter**, three floats in registers |
| 14 | `0xfd8ed28` | `0.5 * max([this+0x230][6], [this+0x230][7])` — height, i.e. half the collision box |
| 15 | `0xfd8ed44` | reads `this+0x228` (lower corner) and `this+0x230`, subtracts — **bounds / centre** |
| 23 | `0xfd8ed3c`.. | `ldr x0, [x0, #0xca8]` then a virtual tail-call, at slots 212-215 (`0xaf68918`, `0xaf66f28`, `0xaf66f38`, `0xaf68794`) — capability-style accessors through a `+0xca8` sub-object |

`Player` (the base) adds ~50 slots before these; position/rotation at the `Actor` level are
further down and still unmapped. The important shape is now known: **3 floats returned in
`s0..s2`, not a struct by hidden pointer.** The old `EngineCall::GetPlayerPosition` entry
described `LocalPlayer* -> Vec3`, which is the wrong calling convention and is corrected.

## Call-site evidence

`update` is reached as record 8 of the table that begins at file `0xe66f08`. The two
accessors at indices 12 and 13 are the `this+0x240` readers that the port needs for the
level and the player; both must be called, never hooked (stack-protector prologues).

Two ways to read `update`, and they agree: the 40-byte prologue signature (already used
by `SignatureScanner`) and record 7 of this table.

## Accessors 10 and 13

Both are `this+0x240` readers with a stack-protector prologue (`mrs tpidr_el0; ldr x9,
[x19,#0x28]; stur x9, [x29,#-8]`), so neither is a safe hook target — but both are safe to
**call**, which is all the port needs:

- slot 13: `resolve(this+0x240)` → `Level*`
- slot 10: `resolve(this+0x240)` then `slot 0x10` of that object → the local player

## Reproducing any of this

```sh
python3 scripts/re/findvtable.py 11LocalPlayer   # class vtable by typeinfo
python3 scripts/re/findvtable.py --slots 7        # dump a table around a slot
```

The tool reads `.rela.dyn` (DT_RELA / DT_RELASZ from `.dynamic`) and uses the **addend**
as the relocated value; it never trusts the bytes in the file at a relocated offset,
because those are routinely `0`.
