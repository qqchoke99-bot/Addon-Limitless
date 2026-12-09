# Reconstructed M17 R2

## Scope

R2 starts at R1 (`85fc76a`) and addresses one concrete native defect demonstrated by the supplied M20 minidump. It does not import M18–M20 features and does not claim to explain the earlier M19 PID 26889 exit.

## Evidence-identified defect

The preserved dump `ee88ff70-dfd3-4317-bec6-f974305761bb.dmp` (SHA-256 `7e7c32c49f5b6ae8021006dca4ac998cc9da1ef43f5d95c8ec625a14ff3eb750`) is a SIGSEGV whose native stack is:

```text
libc memmove
  <- libc++ basic_string::__assign_external
  <- detourScriptEventExec
  <- ScriptEventCommand::execute caller
```

The faulting source pointer is `0x7df55160ec`, copied by a one-byte `memmove`. Disassembly and register reconstruction show that the detour treated the candidate at `ScriptEventCommand + 0x50` as a libc++ long string: its apparent length was `1` and its apparent data pointer was the fault address. `isSafePtr()` accepted the number even though no readable memory was established.

The module-mapping fingerprint uniquely matches the preserved M20 library among M14–M20. It does not identify the older M19 exit's cause. Full preservation details, unwinding, disassembly, and build-matching evidence are in:

`/home/user/tacz-android/validation/crash-ee88ff70/CRASH-ANALYSIS.md`

LeviLamina's `ScriptEventCommand` layout for the target gives a `0x20`-byte `Command` base, `mMessageId` at `0x20`, and `mMessage` at `0x40`. Only `mMessageId` is the script-event ID string. The failing `0x50` candidate lies in/after the `mMessage` representation and is not a string to scan.

## R2 correction

- Read only the known `mMessageId` field at offset `0x20`.
- Match the existing exact workbench and hit-feedback tokens.
- Delete the speculative `self + 0x10 .. self + 0x90` string scan.
- Delete the raw `0xA0`-byte substring fallback.
- Keep passing execution to the original `ScriptEventCommand::execute`.

The regression extracts the actual production helper/detour from the worktree, poisons the `self + 0x50` field with the dump's fake long-string shape, and runs under ASan/UBSan/LeakSanitizer. The current implementation passes for ordinary, workbench, and hit-feedback IDs. The same fixture is run against the exact M17 implementation as a negative control and fails with an ASan access violation, proving that the test exercises the defect.

## Validation and package

- Current R2 script-event regression (GCC ASan/UBSan/LeakSanitizer): PASS.
- Exact-M17 poison-fixture negative control: EXPECTED FAIL, reproduced.
- R1's prior host/runtime/HUD suites and ARM64/API28 syntax checks remain the baseline for unchanged code; R2 does not rerun or replace their evidence.
- Full NDK r28c ARM64/API28 build and link: PASS.
- ELF/dependency audit: PASS, 431/431 API28 dependency symbols resolved, required lifecycle/LCT exports present, 16-KiB LOAD alignment, NX stack, no TEXTREL.
- Packaged library matches the audited output; ZIP CRC and icon checks PASS.
- Final detour disassembly reads `self + 0x20` only.

Packaged artifact:

- `/home/user/tacz-android-builds/TaCZ-Bedrock-Android-1.2.0-beta.1-M17-R2.levipack`
- Bytes: 2,308,503
- SHA-256: `e3c81a02e27573e4231c93fccbd08ef5da763b9973bab5044ad42cbe83183eeb`
- Native build ID: `f46bed7922fe39e6517ac7dc999415ec87819c02`

User and tester device validation subsequently **PASSED** across multiple inputs, sustained magazine dumping, FIRE-button camera drag, and general use, with no reported crashes. R2 is now the known-good baseline for those scenarios. This is user/tester-reported evidence, not independent agent observation; the separate M19 SIGSEGV remains unresolved and universal crash-freedom is not claimed.
