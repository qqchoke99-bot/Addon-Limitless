# Touch-button image provenance

These eight PNGs are UI artwork from the user-supplied
`tacz-m17-r2-source.tar.gz.txt`, source tree `assets/buttons/` (archive SHA-256
`223e57ba66ee567178deff46c7043113833b9a83e735fe6a0ac3938c4e3fc665`, source
commit reported as `e5cd51c666d24609231e7109a11b71b005dcba24` with uncommitted
changes). They are used only for the launcher HUD controls; no M17 engine or
script implementation is included here.

The supplied archive's NOTICE identifies **TaCZ Bedrock for Android**, licensed
under GNU GPL v3.0, and credits author `yan` in its manifest. That NOTICE also
identifies upstream TaCZ authors, third-party libraries and separately reserved
Mojang/Microsoft artwork. It does not state the individual origin or ownership
of these eight button PNGs; no independent claim that they are original or that
third-party artwork is relicensed is made. Verify artwork rights and retain the
source notice before redistribution. The root `LICENSE` contains GPLv3.

The PNGs are embedded in `src/android/TouchButtonIcons.h` for the ModMenu API;
run `python3 scripts/gen_touch_button_icons.py` after updating them or use
`--check` to verify the generated header.
