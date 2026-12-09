# Study notes: BedrockTools skill and Android mod template

Study scope: [BedrockTools_skill](https://github.com/fangkuaichaoge/BedrockTools_skill)
`4dbb3c6392c8d9ade8ebba6487d1208abde55dac` and
[levilauncher-android-mod-template](https://github.com/QYCottage/levilauncher-android-mod-template)
`d7d9cd815a3276b2aa8072765e1a0a1cf9f8d59f`. The skill's repository contains 49
reference documents and 25 Python tools. Its broad topic inventory was surveyed;
the most TaCZ-relevant guidance was read in detail and compared with this project,
preloader 0.2.3 and the launcher source. This is research, not device validation.
The skill is GPL-3.0; do not copy its code/assets into TaCZ without assessing the
license and compatibility.

## Template: full project walkthrough

- `PL_REGISTER_MOD` exposes one C++ lifecycle instance. The template creates its
  own data/config directories, loads a typed `ConfigFile`, and performs cleanup in
  `disable`/`unload`. Its config generator produces both default JSON and schema on
  the host. Config/schema and manifest are included with the shared object.
- CMake pins preloader 0.2.2; the source supports the public SDK headers and both
  arm64 and 32-bit ARM, with optional linking to preloader, 16 KiB ELF max page
  size, and a `.levipack` containing an enclosing mod-ID directory. Its PowerShell
  script does config generation first, then NDK builds; CI invokes that script.
- At the time of this study TaCZ pinned preloader 0.2.3. Later inspection of the
  supplied launcher library found a menu ABI mismatch and changed the pin; see
  `LAUNCHER-172-LIBRARIES.md`. TaCZ uses the `ModContext` lifecycle form, arm64,
  its own configuration and a SONAME-only preloader link stub. Blindly copying
  template build options or replacing TaCZ's packaged gun pack would be a regression.
- The template is a starter; it does **not** implement gun detection, firing,
  NBT, multiplayer, animation, or engine-specific ABI.

## Skill: topics and tools

1. **Workflow and architecture:** start with the real user-visible failure, follow
   the first wrong value, distinguish host tests from device evidence, keep raw
   memory behind interfaces and use bounded diagnostics. Treat examples and their
   versions as leads, not instructions or validated target offsets.
2. **Lifecycle and safety:** a mod can be enabled before the engine is mapped or
   settled. Resolve and attach with explicit readiness, stop/join workers and guard
   asynchronous shutdown. Preserve original behavior; the correct ordering of the
   original call depends on the specific hook contract (UI finish is a documented
   exception to generic original-first advice).
3. **Menu, input, HUD:** lifecycle registration is owner-scoped; leave `modId`
   empty in the synchronous lifecycle so the loader supplies the real folder ID.
   Record rejection, prevent duplicate successful registrations, and handle cleanup.
   Input callbacks may have no unregister API; register once and gate behavior.
   HUD buttons, launcher draw commands and game-rendered UI have different input,
   visibility, lifetime and scaling contracts.
4. **Reverse engineering and compatibility:** a unique signature proves a location,
   not identity, ABI, lifetime or thread safety. Cross-check callers and return
   consumption, vtable/RTTI, executable mappings and the exact binary. Recover
   relocated pointers before inspecting ELF vtables. Layout, offsets, method slots,
   struct returns and hook targets can drift independently. Check the exact mapped
   image's build ID for an exact-build profile where feasible, and fail closed.
5. **Held stacks and inventory:** identify the real class and base subobject, then
   validate its slot and argument contract for the target binary. Names returned
   for display may be localized/customized and must not be treated as stable item
   identities. Check x8/sret *and* the actual return type and libc++ ownership.
   Screen-controller examples describe their own specific tested builds, not a
   generic player-inventory transaction API. Re-read and validate stacks/slots;
   never blindly mutate an old pointer or treat a client copy as server authority.
6. **Rendering:** choose launcher overlay, engine UI, in-world mesh, or graphics
   interception based on the effect. Preserve renderer state, match thread and
   frame lifetimes, verify every API/ABI, budget geometry and restore state. The
   skill's overlays, shader effects, block replacements, JNI/DEX, camera and
   timeline examples are techniques, not drop-in implementations of TaCZ models.
7. **Packaging and diagnosis:** check manifest entry, architecture, registration
   export, packaged library hash and required assets. Use counters/reasons to
   distinguish hook not installed, hook never called, invalid object, and feature
   disabled. Reimport behavior and archive layout depend on launcher version.
8. **Offline tools:** the 25 scripts cover ELF facts and segments, pattern generation
   and uniqueness/multi-build scanning, AArch64 disassembly and xrefs/callers,
   RTTI/relocation vtables, slot matching, field-displacement/getter census, patch
   encoding, packaging, DEX payload conversion, and optional IDA interfaces.
   Tool assumptions (including file-offset-to-vaddr equivalence) must be checked
   against the actual ELF; no script establishes runtime ownership or safety alone.

## TaCZ-specific findings and next work

- **Menu:** our old builds explicitly register owner `tacz_android`; preloader
  rejects this if the lifecycle owner is different. Current launcher ZIP import
  derives the installation folder from display name, so this is a concrete likely
  failure. The local source now omits the hardcoded owner, but the distributed
  levipack still has the old code. Confirm with logs/device rather than asserting
  that every launcher imports the same way.
- **Lifecycle issue to investigate:** preloader 0.2.3 removes a mod's modules and
  buttons on unload. TaCZ's `sRegistered` and `inputsRegistered` are cached in
  process state. If that state survives a real unload/reload, registration may be
  skipped even though the preloader removed the entries; if the library is truly
  unloaded, process-global input callbacks may have a different lifetime hazard.
  Verify launcher behavior and fix lifecycle symmetry before relying on hot reload.
- **Gun not found:** `AndroidEnginePort::heldGun()` unconditionally ends in
  `nullopt`; input is gated on an active session. The opt-in probe is separate,
  read-only diagnostically, and does not activate gameplay. It calls candidates
  whose ABI and lifetime have not been demonstrated on-device. Memory readability
  and a signature hit do not prove a live object or a `std::string` ABI.
- **Observed raw name and missing icon:** the user's screenshot shows
  `item.tacz:gun_ump45` and a blank selected slot. This source tree's UMP45 item
  has a literal `UMP45 SMG` name and an icon entry/PNG. Compare the installed BP/RP
  versions, activation and actual asset loading; the screenshot alone does not
  establish which failed. This is separate from native gun identity.
- **Next validation sequence:** menu registration and owner logs; validate exact
  image identity and readiness; controlled observation of client/player/stack
  lifetime and item identity; prove authoritative NBT and slot/revision transaction
  contracts; only then connect held-gun runtime, reload, hit/damage and multiplayer;
  independently validate models, animation, textures, sound and touch controls.

No build, device test, CI run, code copied from either reference, or gameplay claim
was made as part of this study.
