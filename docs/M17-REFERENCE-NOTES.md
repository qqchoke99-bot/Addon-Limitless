# User-supplied M17 R2: UI reference only

The user supplied `tacz-m17-r2-source.tar.gz.txt` (SHA-256
`223e57ba66ee567178deff46c7043113833b9a83e735fe6a0ac3938c4e3fc665`) and
initially specified UI-only use; they subsequently authorized its gameplay and
engine bridge as well. Its source tree includes uncommitted edits, targets Bedrock
1.26.66.01 RC0, and excludes built artifacts. Do not treat it as a verified
1.26.62 implementation.

The existing TaCZ Android launcher controls now use the four normal/active
fire, aim, reload and switch button images from this archive. Their provenance
and limitations are documented in `resources/android/touch_buttons/NOTICE.md`;
the original supplied notice is preserved alongside it. The launcher still owns
button layout and interaction; the full M17 custom HUD/editor is not ported.
Source registration and packaging have not been Android-built or device-tested.

## M17-style gameplay transport (experimental)

The project now adapts M17's command-request packet / script-event method to
its own server-side fallback. The reference archive is also published at
https://github.com/1999before2000/TaCZLevi (GPL-3.0). The .62 reference image's
packet factory jump table case 0x4d branches to 0xcc39d1c, which allocates the
packet and calls the constructor at 0x0c75a638. The constructor initializes
fields at 0x30, 0x48 and 0x84. Candidate sender/getter/factory RVAs are
0x09b94f84, 0x0cc89c04 and 0x0cc2d31c. The code gates these on build ID
c60fa32908019eecae39ebfe7bac5755dc35cde2 and live instruction checks; matching
bytes do not prove ABI safety, game-thread correctness, command acceptance or
device compatibility. The commands use short-string representation to avoid
allocating a foreign std::string buffer, but shared_ptr and packet layouts still
cross a native ABI boundary. Do not describe this as device-verified.

## Independent port prerequisite

`GunSession::stepProjectiles` previously advanced each projectile once per
`ClientInstance::update` callback, which may run faster than a game tick. It now
uses a per-projectile 50 ms monotonic-clock scheduler, steps each new projectile
once immediately, and caps catch-up at four steps per projectile while dropping
older backlog. This is source-level scaffolding, not a verified Bedrock tick or
pause clock: it samples the current world during catch-up and must be revisited
before enabling authoritative ballistics, especially across pause, world changes
and server timing. The clock tests have not been run on Android.
