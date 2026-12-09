# TaCZ Bedrock Android

A port of **Timeless and Classics Guns Zero (TaCZ) 1.2.0** to **Minecraft Bedrock 1.26.62 on Android**, as a
LeviLauncher `preload-native` mod (`.levipack`).

The upstream project this is ported from is [MRUIAW/TACZ-Bedrock](https://github.com/MRUIAW/TACZ-Bedrock), a
native C++ LeviLamina mod for Windows x64. That codebase is ~97k lines across a Windows client, a dedicated
server and the LeviLamina SDK, so this port takes a **hybrid** approach: the platform-independent TaCZ core is
reused verbatim, and the Android-specific gameplay layer is written on top of the
[preloader-android](https://github.com/LiteLDev/preloader-android) SDK. Camera/aim work will build on the
Addon-Limitless SDK.

## Status

**M17 full-port work in progress:** The actual TaCZLevi M17 source and its HUD,
renderer, gameplay, audio and UI assets are now imported under `src/m17`. The
matching packs are fetched separately with `scripts/fetch_m17_packs.sh`. This is
not yet the active packaged implementation: M17's engine bridge targets .66,
not .62, and its embedded creative-tabs dependency is incomplete. See
[src/m17/README.md](src/m17/README.md).

**Experimental Android firing bridge:** FIRE now attempts to send a short
`/scriptevent` command via a native packet bridge adapted from TaCZLevi M17 R2.
The server-side behavior script rechecks the held item, handles ammo and applies
hitscan damage. The packet bridge is gated to the reference 1.26.62 build ID and
matching live code; its ABI, command permissions, script execution and firing
have **not been verified on device**. The fallback is not the full TaCZ Lua
shooter, rendering, animation or ballistics implementation.

**Milestones 1–3 (portable part): done and verified on the host.**

- `src/core/` — the upstream `src/pack`, `src/model`, `src/lua`, `src/gun` core (~24k lines), plus the small
  platform shims needed off Windows (`client/render/TrailBreadcrumb.cpp`, `std::format` → fmt).
- `tests/` — the upstream unit-test suite (1353 cases). **1334 pass**; the 19 failures are tests that read the
  Windows production sources or the Java 1.1.8 reference pack, neither of which is part of this repository yet.
- `src/main.cpp` — the LeviLauncher mod entry: discovers gun packs and loads them through the core.
- `packs/behavior_packs`, `packs/resource_packs` — the Bedrock item/entity/particle/sound packs.
- `resources/tacz` — the embedded fallback assets (default animations, 20 languages, recipes, textures, models).
- `src/core/items/ItemCatalog` — M3: maps every pack entry to a Bedrock item (identifier, name, icon,
  stack size, creative group, NBT user data); `src/tools/catalog_dump` writes it to JSON.
  Verified on the default pack: 70 guns / 25 ammo / 128 attachments, 0 warnings.

Not done yet: the Android runtime layer that registers those items in game, the first-person
view-model, shooting and ballistics. See [docs/ROADMAP.md](docs/ROADMAP.md).

## Requirements

- **Game:** Minecraft Bedrock `1.26.62.*` on Android (arm64-v8a), LeviLauncher with the preloader.
- **Build:** Android NDK r29, CMake 3.22+, Ninja, a C++20 compiler. All third-party dependencies are fetched
  from GitHub at configure time (no system packages).
- **Tests:** any C++20 compiler (GCC/Clang) on the host.

## Build

Host tests (no Android toolchain needed):

```sh
cmake -S . -B build/host -G Ninja -DCMAKE_BUILD_TYPE=Release
./scripts/fetch_gunpack.sh          # default gun pack for the pack tests
cmake --build build/host --target tacz_host_tests -j
ctest --test-dir build/host --output-on-failure
```

Android mod:

```sh
cmake -S . -B build/android -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 -DANDROID_STL=c++_shared
cmake --build build/android --target tacz_package -j
# -> build/android/tacz_android-1.2.0-arm64-v8a.levipack
```

Import the `.levipack` into LeviLauncher. Gun packs are read from `<mod dir>/data/gunpacks`,
`<mod dir>/gunpacks` or `/sdcard/games/tacz/gunpacks`; bundle the default pack with
`./scripts/fetch_gunpack.sh` before packaging.

### Trying the experimental firing bridge

Back up the world, fully exit Minecraft, import the new `.levipack`, and restart
LeviLauncher. Enable the bundled TACZ behavior and resource packs for the world.
In a creative test world, select a `tacz:gun_*` gun and tap the TaCZ FIRE button
while aiming at a mob. On script execution a creative shot shows `TaCZ shot —
creative`; this feedback does not prove the target was hit. The Reload button
requests reload, and holding FIRE sends heartbeats for automatic-mode guns.
The gameplay HUD must be open; the script also expires held fire if a release is
lost. Both the packet path and actual server delivery still need device testing.

The fallback uses instant raycasts and a vanilla placeholder sound; it is not full
TaCZ ballistics, models, attachment effects or reload scripting. A world needs the
behavior script enabled, and the server must accept the command packet and
`scriptevent` (including its permissions/cheat settings). The native bridge is
restricted to one reference engine Build ID, so a different 1.26.62 build will
leave it disabled. Do not install a second TaCZ native implementation or a
conflicting behavior pack alongside it. Minecraft's normal use/interact control
also remains an unverified alternative; both paths share a shot cooldown.

## Layout

```
CMakeLists.txt          host tests + Android mod + .levipack packaging
manifest.json.in        LeviLauncher preload-native manifest
scripts/                asset generator, gun-pack fetch, levipack packager
src/main.cpp            Android mod entry (PL_REGISTER_MOD)
src/core/               ported TaCZ core (pack/model/lua/gun + platform shims)
tests/                  upstream unit tests
resources/tacz/         embedded fallback assets
packs/                  behavior/resource packs (gunpacks fetched on demand)
docs/ROADMAP.md         milestones toward full TaCZ parity
```

## Credits & license

- **TaCZ** — [MCModderAnchor/TACZ](https://github.com/MCModderAnchor/TACZ), and the Bedrock port
  [MRUIAW/TACZ-Bedrock](https://github.com/MRUIAW/TACZ-Bedrock). Code is GPL-3.0; TaCZ names, gun-pack designs
  and assets are CC BY-NC-ND 4.0 and remain theirs.
- **TaCZLevi M17 R2** — [1999before2000/TaCZLevi](https://github.com/1999before2000/TaCZLevi), GPL-3.0; reference for the native command-packet / script-event approach.
- **preloader-android** — LiteLDev.
- **Addon-Limitless SDK** — camera/aim reference.
