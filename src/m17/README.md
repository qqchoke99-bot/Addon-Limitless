# M17 R2 import — Android port in progress

This directory contains the full native source, touch artwork, ingredient art,
font, generator and LCT patches from the user-provided M17 R2 archive
(SHA-256 `223e57ba66ee567178deff46c7043113833b9a83e735fe6a0ac3938c4e3fc665`).
The same archive is published by [TaCZLevi](https://github.com/1999before2000/TaCZLevi).
Its included `SOURCE_INFO.txt` explicitly says it is a working tree with
uncommitted changes, not the exact source corresponding to the previously
reported device-tested R2 binary. It targets **1.26.66.01_RC0** and does not
work on 1.26.62 simply by compiling it.

The import is kept separate from `src/android` so its UI, Lua runtime,
ballistics, rendering, audio and touch state are not mixed with the fallback.
Its own server script is `scripts/main.js`. The matching full behavior/resource
packs, including the original bundled default gun pack, are fetched at pinned
commit `d3687e95f889222a38210db7a9deb93ae2ccc319` using
`scripts/fetch_m17_packs.sh`; they use `tacz:ak12`-style identifiers, whereas the
fallback uses `tacz:gun_ak12`. Do not install or run the two implementations
together. Importing over the old pack can leave files from the previous version;
remove conflicting old packs using the launcher/game UI after backing up worlds.

## Building the import

`TACZ_BUILD_M17=ON` adds the `tacz_m17_android` Android-only build target. This
is an integration/compile target, **not a working 1.26.62 package**. It keeps
M17's `.66` Build ID guard and old engine hooks unchanged while the .62 ABI is
investigated. M17 uses native calls and foreign C++ objects whose safety is not
established by matching instruction bytes. The M17 archive includes three LCT
patch files but not the full LeviCreativeTabs 1.0.3 source; the build supports
`-DTACZ_M17_LCT_ROOT=<source directory>` if that source is provided. Otherwise
only the external-provider mode is compiled, and embedded creative tabs are
missing. The `M17-R2-BASELINE.md` and `SOURCE_INFO.txt` files are historical
upstream provenance, not instructions for this checkout or proof of this port.

## Changes made during import

* `GunRuntime.cpp`: adapt M17's working-tree default-attachment validation to
  the portable core's `InstalledAttachments` resolver signature.
* `CreativeTabsBridge.cpp`: explicitly report when the embedded LCT source is
  missing rather than silently implying it is installed.
* The font license is included at `assets/fonts/LICENSE-Monocraft.txt`; the
  source archive's credits are in `NOTICE`, and the ingredient source records
  are in `assets/ingredients/SOURCES.json`.

No host tests have been run. A native Android compile and a device test are
separate and neither establishes full parity by itself.
