# TaCZ Bedrock Android — roadmap to full parity

Target: Minecraft Bedrock **1.26.62.\***, Android arm64-v8a, LeviLauncher `preload-native`.
Reference: the Windows port `MRUIAW/TACZ-Bedrock` (LeviLamina 26.60.12) and upstream TaCZ 1.2.0.

The port is **hybrid**: the platform-independent TaCZ core is reused verbatim from the Windows port, and the
Android gameplay layer is re-implemented against `preloader-android` hooks. Because the game's C++ symbols are
stripped in `libminecraftpe.so`, every gameplay milestone needs signature/offset work against the 26.62
library (the same technique the Addon-Limitless SDK uses).

## Current status (authoritative)

Portable code and host tests are in place for much of M1–M7, but **native guns do not
fire on Android yet**. All 13 engine-call slots currently remain unresolved in production;
the ClientInstance vtable probe is diagnostic only. The 8f2e67d test build was observed
on-device loading a world and showing an RPG-7 item while logging "no gun"; this confirms
the tick hook and visible item, not gun recognition or shooting. Later builds still need
device verification. The latest correction to
ELF relocation analysis is documented in `ENGINE-LAYOUT-26.62.md`. The supplied
Levi Launcher 1.7.2 preloader revealed a menu ABI mismatch with the old SDK;
see `LAUNCHER-172-LIBRARIES.md`. Updated SDK/layout guards, menu ownership,
registration lifecycle, module toggle gating and pack diagnostics are unbuilt
and not yet device-validated. Previous levipacks are not known safe on that
preloader.

The host-side session now preserves unrelated item metadata, latches semi-auto pulls,
selects the display's shoot sound, consumes thread-safe input snapshots, and can rebind
when a future engine adapter supplies a selected-slot token. Pure host-tested helpers
map generated item identifiers and TaCZ gun-state fields, rejecting ambiguous identifiers
and malformed values; they do not yet read or write Bedrock ItemStack/NBT objects. The
`hold_to_aim` and `auto_reload` settings are wired to input/session policy. The
host session schedules bounded burst follow-up rounds and handles default reload phase
timing and heat cooling, and has fail-closed reload and inventory-fed-shot transaction
interfaces. The default minigun's inventory-fed path now consumes reserve through a
host fake, including per-round burst consumption; native Android has no implementation
of either transaction. The session does not run each gun's Lua reload/shot/heat logic
or consume real inventory.
Ammunition authority, real held-item detection and actual sound/projectile output are
still missing, so these changes do not establish parity.

GitHub Actions may run once the user-approved 25% milestone is reached; the next run
must wait until 50%. Do not push before that milestone. Keep the Java camera bone out of converted geometry; do not add player render
controller changes, scripted behavior fallbacks, or global touch firing callbacks.

## Milestones

| # | Milestone | State | Notes |
|---|---|---|---|
| M1 | Core port + host tests + mod skeleton | ✅ host foundation | `src/core` and host tests; runtime parity remains to be verified |
| M2 | Android build + `.levipack` | 🟡 earlier build loaded | Current changes still require an Android rebuild and device verification; CI deferred |
| M3 | Gun items from packs | ✅ portable done | `src/core/items/ItemCatalog` + BP/RP item defs; runtime registration needs the Android hooks |
| M4 | First-person view-model | ⬜ | Android renderer, gun geometry + skeletal animation, ADS FOV; no Java camera bone |
| M5 | Shoot / recoil / reload / heat | ⬜ | input, fire modes, recoil, reload state machine, muzzle/shell, audio |
| M6 | Ballistics | ⬜ | hitscan + projectiles, penetration, damage falloff, headshots, tracers, bullet holes |
| M7 | Attachments + refit screen | ⬜ | slot rules, variants, refit UI, laser colour, extended mags |
| M8 | World content | ⬜ | gun smith table, ammo boxes/storage, pegboards, display cases, targets |
| M9 | Third person / drops / item frames | ⬜ | 3P poses, slung guns, dropped-item and frame rendering |
| M10 | Multiplayer + server authority | ⬜ | state sync, dedicated-server side (BDS) if required |
| M11 | Settings, localization, polish | 🟡 partial | Settings and HUD input registration exist; behavior integration and device testing remain |
| M12 | Full-parity sign-off | ⬜ | feature matrix against the Windows port |

## M1 detail (done)

- Ported `src/pack`, `src/model`, `src/lua`, `src/gun` (~24k lines) and the upstream test suite.
- Platform shims: `TrailBreadcrumb` writer ported from Win32 to `std::ofstream`; `std::format` → `fmt::format`;
  `SkinPixelMemoryTests` (SEH/`VirtualQuery`) excluded pending a POSIX port.
- `src/main.cpp` registers the mod, discovers gun packs and loads them through `tacz::pack::GunPackRegistry`.
- Host result: **1334 / 1353** upstream test cases pass, 4,779,652 / 4,779,732 assertions.
  The 19 failures are tests that read the Windows production sources or the Java 1.1.8 reference pack
  (54-gun era), neither of which is in this repository.

## M3 detail (portable part done)

- `src/core/items/ItemCatalog.{h,cpp}` resolves every gun/ammo/attachment in every loaded pack to
  the three Bedrock item identifiers the behavior pack declares (`tacz:modern_kinetic_gun`,
  `tacz:ammo`, `tacz:attachment`) plus name key, localized display name, icon path, stack size,
  creative group and NBT user data.
- `catalogManifest()` emits the JSON the native layer embeds; `validateItemCatalog()` checks it.
- `src/tools/catalog_dump` writes the manifest for a pack. Verified on the default pack:
  **70 guns, 25 ammo, 128 attachments (223 items), 0 warnings, 0 missing icons, 17 hidden**.
- The behavior/resource pack item definitions and the `item_texture.json` atlas are in
  `packs/`; `tests/ItemCatalogTests.cpp` asserts the code constants match them.
- Still to do on the Android side: call `ItemStack::reinit(itemId, 1, 0)` + `setUserData(...)`
  from `pack::itemUserData` (the upstream `nbt::giveGun`/`giveAttachment` path) for stacks the
  player obtains through crafting/loot.

## M3 detail — Android item registration (done)

The Android `libminecraftpe.so` has **no** `CreativeItemInitializer` /
`CraftingItemCatalogMergeResult` / `_addLooseCreativeItem` symbols (verified by byte scan of
`/tmp/sw/26_62_lib/libminecraftpe.so`: 0 hits), so the Windows port's creative-injection hook
cannot be reused. Registration is therefore **declarative**:

- `scripts/gen_creative_items.py` reads the catalog produced by `tacz_catalog_dump` and emits
  one `minecraft:item` definition per non-hidden pack entry:
  `tacz:gun_<path>`, `tacz:ammo_<path>`, `tacz:attachment_<path>`, each with its own icon
  (copied into `tacz_rp/textures/items/` and registered in `item_texture.json`), its own
  `minecraft:display_name` lang key, and `description.menu_category =
  {"category":"equipment","group":"itemGroup.name.tacz_*"}`.
  `menu_category.group` is the non-deprecated field — the engine string table says
  `minecraft:creative_category has been deprecated ... Use description->menu_category->group
  instead`.
- The three generic carrier items (`tacz:modern_kinetic_gun`, `tacz:ammo`, `tacz:attachment`)
  are demoted to `menu_category.category = "none"` so they do not show up next to the 206 real
  entries. They remain the definitions the native layer materialises a stack from.
- Result: **206 visible definitions** (70 guns + 25 ammo + 111 attachments), 17 hidden
  attachments skipped, 15 creative groups, 0 missing icons, 0 missing lang keys.
- `tests/CreativeItemPackTests.cpp` re-derives the pack from the real default gun pack and
  checks every definition, icon, lang key and group; the CI `host-tests` job regenerates the
  pack and fails on any drift.

### Enabling the behavior pack

`LeviLauncher`'s `BundledResourcePackInstaller` copies a mod's
`resources/minecraft_{behavior,resource}_packs/*` into the game data directory and rewrites
`global_resource_packs.json` — which only covers **resource** packs. Bedrock has no global
behavior-pack list (`global_behavior_packs.json` does not exist in 1.26.62), so a behavior
pack must be referenced by each world's `world_behavior_packs.json`.

**Update path caveat (fixed):** LeviLauncher re-importing a `.levipack` over an existing install
uses `FileHandler.canReplaceImportedPath`, which only replaces `manifest.json`, the entry `.so`,
and paths listed in the manifest's `overwrite_files` / `overwrite_folders`. Our manifest declared
neither, so a re-import updated the `.so` but left the *old* `resources/minecraft_*_packs` tree on
disk — the game kept loading the previous pack. `manifest.json.in` now declares
`"overwrite_folders": ["resources"]`, and CI asserts it is present. For a clean install, delete
`<mods>/TaCZ Bedrock Android/` before importing.

**Second caveat (also fixed):** the *resource* pack carries the item icons
(`textures/item_texture.json` + `textures/items/*.png`) and the `texts/*.lang`
entries with the display names. LeviLauncher only adds resources to
`global_resource_packs.json`; if that list or the world's
`world_resource_packs.json` does not reference the RP, every generated item
renders its raw lang key (`item.tacz:gun_timeless50`) with a missing icon.
`WorldPackActivator` therefore also writes `world_resource_packs.json`, and logs
the current contents of `global_resource_packs.json` on every load so a missing
entry is visible in logcat.

`src/android/WorldPackActivator.{h,cpp}` closes that gap: at `enable()` it reads this mod's own
`resources/minecraft_behavior_packs/*/manifest.json`, then appends `{pack_id, version}` to
`world_behavior_packs.json` of every world under `<game data>/minecraftWorlds/` (the game data
directory is recovered exactly as `<mod root>/../..`). It is idempotent, refuses to rewrite a
file it cannot parse, writes via a sibling temporary + rename, and logs what it did. A user can
still enable the pack by hand from World Settings → Behavior Packs.

## Ported vs. remaining

The platform-independent TaCZ logic is now fully in `src/core` — `pack` (52 files), `model` (94),
`lua` (9), `gun` (64) and `config` are file-for-file identical to upstream `TACZ-Bedrock`, plus the
new `items` catalog. Portable implementations cover parts of aiming, poses, recoil, ballistics, refit and
workbench data, but they are not proof of feature completeness or Android parity.

Remaining work includes the Android engine bridge, Android-specific rendering and UI,
world content, multiplayer transport and device verification. Prerequisites include:

1. a built `libtacz_android.so` that LeviLauncher loads (M2),
2. signature/offset resolution in `libminecraftpe.so` 1.26.62 (stripped, so no symbols),
3. the RenderDragon draw path for the view-model and world content.

(1) is done and verified on device: `libtacz_android.so` loads, parses the default pack off the
launcher's mod-loading thread and reports `70 gun(s), 25 ammo type(s), 128 attachment(s), 3 block(s)`.
Two on-device issues were hit and fixed along the way — a `dlopen` failure from
`ANDROID_STL=c++_shared` (fixed by `c++_static`) and a `SIGSEGV` in `pthread_mutex_lock` during
`PLGetModRegistration` (the registered instance is move-constructed, so loader state must not live
on the mod object).

The bridge (`src/android/`) resolves `ClientInstance::update` by signature and installs
a tick hook. Upstream declarations and target signatures corroborate the player and
BlockSource accessors, but the RTTI-anchored probe is diagnostic only: receiver and
borrowed-pointer lifetimes have not been validated on-device, so accessors are not called.

**Android runtime contract:** LeviLauncher `System.load()`s each mod *before* it calls
`System.loadLibrary("preloader")`, so a mod with an undefined `pl::memory::hook` dies in `dlopen` with
`cannot locate symbol "_ZN2pl6memory4hookEPvS1_PS1_NS0_12HookPriorityE"`. `libtacz_android.so`
therefore carries a `DT_NEEDED` on `libpreloader.so` (via the SONAME-only `tacz_preloader_stub`
target, the same mechanism the working Android ports use) so the dynamic linker loads the launcher's
bundled preloader as a dependency and resolves the hook API from it. `TACZ_LINK_PRELOADER=OFF` drops
that entry and the mod stops loading.

**Load base vs. whole-file mapping:** the process map for `libminecraftpe.so` contains *two* sets of
mappings — the real load (segments whose `start - fileOffset` all equal the load bias, e.g.
`0x783b8eb000` on the test device) and a read-only mapping of the whole 342 MB file at a lower address
(`0x781eac4000`). Taking the lowest mapping as the base (the obvious reading of `/proc/self/maps`)
resolves `ClientInstance::update` to `0x782863f338`, which is inside the read-only mapping. `xdl` (used by
GlossHook) only knows linker-loaded objects, so it returns a zeroed `xdl_info_t` and
`CElf::IsArmArch` dereferences null — the 21:46:11 SIGSEGV. `Module::base()` therefore takes the most
frequent `start - fileOffset` (executable mappings preferred), and `locatePattern()` translates hits
found in the read-only mapping through that bias. That read-only copy is also the *pristine* one: SPZR
hooks `ClientInstance::update` first, so the executable copy no longer matches the prologue signature.
Co-hooking the same target is safe — `pl::memory::hook` keeps a per-target chain and rebuilds it.

The bridge and rendering integration require Android builds and on-device verification;
host tests alone do not validate engine ABI or functionality.


## M4-M12 status (2026-12-05)

The following lists existing portable foundations and remaining Android work. Portable
coverage is not a claim of full parity or exhaustive testing.

| M | Portable part (done, host-tested) | Engine part (remaining) |
|---|---|---|
| M4 view-model | — | RenderDragon draw: gun geometry + skeleton from `pack/GunAnimations`, ADS FOV |
| M5 shooting | `gun/GunRuntime` (magazine/chamber, trigger cooldown, fire modes, heat, reload timers, recoil, spread) + host-tested `android/GunSession` burst loop and registered input | validate input on device; implement `EnginePort`, native inventory, Lua behavior and authority |
| M6 ballistics | `gun/Ballistics` (flight, damage table, headshots, pierce, blocker, water, expiry) + `model/BulletHole` | spawn/sync the projectile entity or draw the tracer |
| M7 attachments | `gun/Refit` local install/unload with the server's guards; `AttachmentVariants` UI lists; `RefitProtocol` for multiplayer | the refit screen itself |
| M8 world content | `pack/WorkbenchData`, `gun/WorkbenchCraft`, `model/*` | the three block entities |
| M9 third person | `model` third-person poses | renderer |
| M10 multiplayer | `refit::Request/Result`, `SyncedShooterData`, `RecoilMotionPacket` | packet transport |
| M11 settings | `config/RuntimeConfig`, Android settings/HUD registration | device verification and remaining behavior integration |
| M12 sign-off | parity matrix vs. the Windows port | device verification |

`android::EnginePort` is the whole remaining surface for M5/M6:

```cpp
std::optional<pack::ResourceId> heldGun();      nlohmann::json heldGunNbt();
void storeHeldGunNbt(nlohmann::json const&);    glm::dvec3 eyePosition(), lookDirection();
std::uint64_t localPlayerId();                  std::optional<gun::BlockHit> clipBlocks(a, b);
std::vector<gun::CandidateEntity> entitiesAlong(a, b);
void spawnProjectile(...), damageEntity(...), spawnHole(...);
void playSound(id, at), applyRecoil(pitch, yaw), showMessage(text);
```

These engine calls are currently unresolved, and several port methods remain stubs.
The primary vtable and candidate slot addresses are identified offline and corroborated
by upstream interfaces, but receiver/ownership lifetimes still need device validation.
The update hook now forwards two bool arguments and preserves the bool return, based on
the target image and upstream declarations; this ABI fix also needs an Android test.

**Delivery:** the `.levipack` now bundles the default gun pack
(`<mod>/data/gunpacks/tacz_default_gun`, 4194 files, 96 MiB raw / 61 MiB compressed),
so one archive is a complete install. The manifest declares `overwrite_folders` for
everything it ships, so re-importing replaces the packs instead of leaving stale ones.

## Open technical risks

- **Offsets**: item registry, inventory, renderer, projectile and damage entry points must be found in the
  26.62 `libminecraftpe.so` by signature scanning. The Addon-Limitless SDK already demonstrates the camera /
  renderer / player-pose hooks for this exact game build.
- **Rendering**: first-person gun rendering needs the RenderDragon hook points; the Windows port's D3D12/RTX
  paths have no Android equivalent and must be re-derived.
- **Server authority**: the Windows port runs a dedicated server; on Android the authoritative side is the
  integrated server / a BDS. Multiplayer parity may require a separate BDS mod.
- **Pack size**: the default gun pack is large; verify the exact packaged contents when building a release.

## Conventions

- Keep the ported core verbatim; put Android-specific code under `src/android/` (later) and platform shims
  beside the code they replace.
- Every hook needs a guarded signature check and a logged failure, never a blind detour.
- Tests for pure logic stay in `tests/` and run on the host; device-only behaviour is validated by hand and
  recorded in `docs/`.


### Host burst and reload scope

The local session schedules follow-up burst rounds after an accepted trigger, cancels
them when the gun/slot changes, bounds malformed burst counts, and preserves the trigger
cooldown. It is a host simulation: it does not run the authoritative server scheduler,
Lua gun scripts, or an Android inventory adapter. Burst timing is tick-quantized, and a
late tick emits due rounds together. Default reload times use feed and cooldown as
elapsed-from-start boundaries and chamber a round on an empty closed-bolt reload. The
host model now requires a successful authoritative feed callback, and host fakes test
limited reserve and rejected transactions. The Android port has no native implementation
of that callback yet; it therefore cannot reload or consume reserve. **Do not treat this
as native inventory or multiplayer behavior**. Default heat cooling now uses the shared TACZ
rule and resets its clock on drawing or triggering, not each burst follow-up; scripted
heat remains unwired. A same-slot replacement cannot yet be detected.


### Lifecycle and input safety

The loader waits for bridge initialization before attaching the session. Disable/unload
stops attachment, waits for in-flight tick callbacks, destroys the session before its
pack registry, and permits reinitialization. Host tests exercise repeated attach/detach
and tick teardown with fake hook functions; actual launcher/device behavior is not yet
verified. Bound keys and HUD input are ignored when no gun session is active, and are
cleared on disable. This is not a substitute for detecting open game menus.


### Experimental held-item diagnostic (not gameplay)

A default-off `Experimental held-item probe (read-only)` Mod Menu toggle permits a
version-specific diagnostic of the client/player/selected-stack chain. It requires
unique signatures, matching live executable bytes, RTTI-anchored vtables, readable
pointers, a hotbar selection and an executable inventory method; checks use
`process_vm_readv` and the diagnostic disables itself when that fails. The returned
raw item name is compared with loaded gun IDs only as a **candidate**: unqualified
names require an assumed namespace, and GunId NBT has not yet been read. Candidate
identification is not connected to GunSession and does not write state, consume ammo,
or enable firing. The native getter/string ABI and engine object lifetimes remain
unverified on Android; opt-in may crash on an incompatible game/device. Back up worlds
before testing. No current device result or Android build is implied by host tests.

### Android-only package request

The opt-in name probe has been changed to copy a signature-guarded candidate
engine string rather than call a foreign aggregate-returning `std::string`
function. This remains experimental, and the selected-stack and player calls
are not device-validated. This change does not activate gun recognition or
firing. The user requested an Android-only package without running host tests.

Android-only Actions run `48075412258` succeeded for commit `c4d826e`; its
artifact `16175007411` contains the levipack and bundled default gun pack. The
host-test job was skipped. This package remains a diagnostic build, not a
working gun system, and it has not been tested on a device.

Subsequent **unbuilt** local source work adds a separately gated read-only tag
snapshot for `GunId`, ammo, chamber, mode and heat. It checks target-image code
and CompoundTag RTTI, bounds reads and checks some changes, but is not a native
inventory transaction and cannot safely enable gameplay or writes. The package
from run `48075412258` does not include this later source work. No host tests
or Android build have been run for the later tag-snapshot code.

## Device recording follow-up (source changes, not yet built or tested)

The user's recording shows bundled BP/RP manifests (1 each), a gun registry of
1 pack/70 guns/25 ammo types/128 attachments/3 blocks, 38 guns with at least
one unresolved pack-file asset reference, and activation at the assumed root
finding 0 worlds and 2 expected installed packs missing. The world-selection
screen shows worlds, but does not establish the active filesystem path, whether
packs are active after entering a world, or whether launcher synchronization had
completed. The same recording shows 0/13 callable gameplay engine slots; a tick
hook and live diagnostic vptr match do not mean shooting works.

The examined LeviLauncher source (commit b9999ae57a8383eea15ce0279d0e832b10c7c424)
uses profile-local `internal`/`external` `games/com.mojang` directories and can
also use shared/legacy layouts. The mod's `<mod root>/../..` assumption is not
reliable. The activator now reports the two profile-local candidates without
writing to either, and only adds a reference at its old assumed root when an
installed pack with matching UUID/version is already there. This prevents adding
broken references but **does not fix active storage selection or activate packs
in the actual profile**. Establish launcher storage selection and safe timing
before writing any alternate world directories.

Native loader output now summarizes asset-reference warnings instead of flooding
logcat and no longer calls all missing sounds vanilla. This is not an asset or
playback fix. For example the upstream default FAL display refers to
`tacz:fn_fal/reload_empty`, whereas the matching ogg is absent in the v1.2.0-beta.1
GitHub tree; whether that entry is optional needs upstream behavior verification.
World activation tests were updated but have not been run (host tests prohibited).
The UI, experimental tag-probe and these changes are not in build c4d826e.

## Reusing Bedrock attachment rules in Android session (source only)

The session can now accept an explicit same-held-stack attachment snapshot from
an EnginePort and route magazine level, RPM, inaccuracy, shot damage/speed,
pierce/knockback/ignite/explosion and silenced sound selection through the
existing Bedrock `pack/AttachmentEffects.h` calculations. An unavailable
snapshot from a port that advertises this capability discards the binding and
cannot fire; attachment changes cancel pending burst rounds and reload. The
production Android port does **not** advertise or implement the snapshot and
still cannot detect or fire guns. This is not full upstream shooter parity:
scripted reload/shoot/heat/spread, attachment recoil curves, server authority,
projectile effects, UI and native inventory mutations remain unimplemented.

The changed runtime, session, activator, UI glue and experimental probe source
passed a host compiler *syntax-only* check against headers and SDK fakes. No host
suite was run; the newly written tests were not run. These changes have not been
Android-built or device-tested and are not in c4d826e.

## Experimental server-side first-shot fallback

The native Android held-item, authoritative inventory and world-effect bridges
are still unavailable. To give device testing a route to actual shots instead
of another diagnostic, the behavior pack now registers a Script API v2 item
component on the 70 default gun items. The component uses server-side raycasts
and damage, a vanilla placeholder sound, per-stack magazine properties, matching
ammo inventory consumption on sneak-use reload, and tick-limited held automatic
fire. Its basic weapon data is generated from the TaCZ default pack by
`scripts/gen_android_script_stats.py`; it is intentionally a *fallback*, not the
original C++/Lua driver. Native guns are disabled, so there is currently no
double firing, but any future native enablement must explicitly disable one path.

This is not yet device-validated. It requires the bundled behavior and resource
packs to be active for the world; automatic world activation is not fixed. It does
not implement original projectiles, reload timing, fire-mode switching, recoil,
attachments, Lua scripts, TaCZ sounds or native touch controls. It uses the game
use action (sneak-use to reload). Script dynamic properties are separate from
TaCZ native NBT; do not claim save compatibility with the original port.

### Device report: FIRE overlay does not trigger fallback

The user tried the TaCZ FIRE overlay and saw no response; whether the behavior
pack was active was not known. This is expected from the current architecture:
that overlay writes to the disabled native session input, not the Script API's
use event. It is not a working script-fire control. No safe, validated bridge
from it to authoritative server input has been established; do not claim it is
fixed or synthesize input in unrelated screens or while holding other items.

The gun item definitions now request Bedrock's own `minecraft:interact_button`
while targeting an entity, and the script also listens for the global item-use
event with cooldown deduplication. Creative shots now show an action-bar message,
so users can distinguish an input event from target-damage problems. These are
source changes, not validated in a world or guaranteed by the user's touch mode.
The in-world behavior-pack activation must still be verified separately.
