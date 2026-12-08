# User-supplied M17 R2: UI reference only

The user supplied `tacz-m17-r2-source.tar.gz.txt` (SHA-256
`223e57ba66ee567178deff46c7043113833b9a83e735fe6a0ac3938c4e3fc665`) and
specified that it is **only for UI**, not engine hooks, gameplay, scripts or
other systems. Its source tree includes uncommitted edits, targets Bedrock
1.26.66.01 RC0, and excludes built artifacts. Do not treat it as a verified
1.26.62 implementation.

The existing TaCZ Android launcher controls now use the four normal/active
fire, aim, reload and switch button images from this archive. Their provenance
and limitations are documented in `resources/android/touch_buttons/NOTICE.md`;
the original supplied notice is preserved alongside it. The launcher still owns
button layout and interaction; the full M17 custom HUD/editor is not ported.
Source registration and packaging have not been Android-built or device-tested.

## Independent port prerequisite

`GunSession::stepProjectiles` previously advanced each projectile once per
`ClientInstance::update` callback, which may run faster than a game tick. It now
uses a per-projectile 50 ms monotonic-clock scheduler, steps each new projectile
once immediately, and caps catch-up at four steps per projectile while dropping
older backlog. This is source-level scaffolding, not a verified Bedrock tick or
pause clock: it samples the current world during catch-up and must be revisited
before enabling authoritative ballistics, especially across pause, world changes
and server timing. The clock tests have not been run on Android.
