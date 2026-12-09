# M17 R2 — locked development baseline

## Decision

As of **2026-12-07**, development continues from **M17 R2**. M18, M19, and M20 are abandoned as implementation bases. Their packs, logs, symbols, and crash artifacts remain archived evidence only; they are not sources for cherry-picks, forward-ports, or future rebuilds.

## Known-good artifact

- File: `/home/user/tacz-android-builds/TaCZ-Bedrock-Android-1.2.0-beta.1-M17-R2.levipack`
- Bytes: 2,308,503
- SHA-256: `e3c81a02e27573e4231c93fccbd08ef5da763b9973bab5044ad42cbe83183eeb`
- Native build ID: `f46bed7922fe39e6517ac7dc999415ec87819c02`
- Source commit: `b7546f4` (`rebuild/m17-r2`)
- Base correction: R1 `85fc76a`, including ordered HUD delivery
- Drive: `16mC4EAL1eFFRms1c1Vx-gMQzwB2inBPl`

The baseline pack must remain byte-identical. Future builds use new filenames and hashes so this artifact remains available for rollback and controlled comparisons.

## Why this is the baseline

R2 removes the `ScriptEventCommand` speculative string scanner that the supplied M20 minidump proved could feed an invalid pointer to `memmove`. It reads only the actual message-ID field. R2 also retains the validated HUD callback/epoch correction.

The user and testers subsequently reported **no crashes** across multiple inputs, sustained magazine dumping, FIRE-button camera drag, and general use. This is recorded as user/tester-reported device validation for those scenarios, not independent agent observation or a claim that every possible native failure is impossible. The separate M19 PID 26889 evidence remains unresolved.

## Development rules going forward

1. Branch future work from `baseline/m17-r2`; never use M18–M20 as a merge or feature source.
2. Add one isolated feature or correction at a time. Do not bundle unrelated camera, audio, recoil, timer, renderer, or milestone changes.
3. Preserve `.levipack`-only/pack_only delivery, LeviLauncher 1.7.2, the authentic M14 addon, merged LCT 1.0.3, authentic art, default-on configurable FIRE drag, and HUD editor/bonus functionality.
4. Run focused host/regression checks before packaging. Build and statically audit each new package, then obtain device validation before promoting it to known-good.
5. Compare any regression against this exact R2 artifact. Preserve new crash artifacts with the new build identity rather than inferring their cause from M19/M20 evidence.

## Git anchors

- Development branch: `baseline/m17-r2`
- Known-good tag: `baseline/m17-r2-known-good`
- Source-fix tag: `rebuild/m17-r2` → `b7546f4`
- Package-evidence tag: `rebuild/m17-r2-package` → `c8c87b5`

Archived M18–M20 artifacts are intentionally excluded from the baseline lineage.
