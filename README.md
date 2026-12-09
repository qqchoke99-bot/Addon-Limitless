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

**Experimental Android firing fallback:** The bundled behavior pack has a server-side
Bedrock Script API hitscan implementation for the 70 default guns. It uses the default
pack's base damage, magazine size, fire rate and other basic values; it is **not** the
original TaCZ script driver and has not yet been verified on a device. The native
Android shooting bridge remains incomplete. See below for how to try the fallback.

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

### Trying the experimental firing fallback

After importing, restart the launcher so it can synchronize the bundled packs.
In the world's edit screen, activate **TACZ Bedrock** in both Behavior Packs and
Resource Packs. Enter the world, pick a `tacz:gun_*` gun from creative inventory,
and use the normal Minecraft **use** control while aiming at a mob. In creative it
uses unlimited ammo; in survival a gun starts with a full magazine and sneak + use
reloads it from matching `tacz:ammo_*` items. Hold use for guns whose initial mode
is automatic. This is an unverified first implementation: its shots use an instant
raycast and a vanilla placeholder sound, not TaCZ's native ballistics, animation,
touch fire button, attachment effects, or full scripted reloads. World scripts must
be enabled and the behavior pack must actually be active. Do not enable a future
native shooting implementation alongside this fallback without disabling one of them.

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
- **preloader-android** — LiteLDev.
- **Addon-Limitless SDK** — camera/aim reference.
