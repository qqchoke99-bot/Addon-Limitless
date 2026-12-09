#!/bin/sh
# Fetch the exact public TaCZLevi behavior/resource packs without checking the
# 62 MB compressed gun pack into this repository. These are M17's matching
# items, identifiers, scripts, models and assets, NOT the old fallback packs.
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
DEST="${1:-build/m17-packs}"
REF=d3687e95f889222a38210db7a9deb93ae2ccc319
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
git clone --quiet --filter=blob:none --no-checkout https://github.com/1999before2000/TaCZLevi.git "$TMP/repo"
git -C "$TMP/repo" sparse-checkout init --cone
git -C "$TMP/repo" sparse-checkout set tacz_bp tacz_rp
git -C "$TMP/repo" checkout --quiet --detach "$REF"
test "$(git -C "$TMP/repo" rev-parse HEAD)" = "$REF"
test -f "$TMP/repo/tacz_bp/scripts/main.js"
test -f "$TMP/repo/tacz_rp/gunpacks/tacz_default_gun.zip"
cmp "$ROOT/src/m17/scripts/main.js" "$TMP/repo/tacz_bp/scripts/main.js"
echo "a2ef703590162c75f9bd7de5eb94c587893f8ee2d6f8719a85bbb7938f04feca  $TMP/repo/tacz_rp/gunpacks/tacz_default_gun.zip" | sha256sum -c -
mkdir -p "$DEST/behavior_packs" "$DEST/resource_packs"
# Do not overlay stale versions: refuse an already populated destination.
test ! -e "$DEST/behavior_packs/tacz_bp" && test ! -e "$DEST/resource_packs/tacz_rp"
cp -R "$TMP/repo/tacz_bp" "$DEST/behavior_packs/tacz_bp"
cp -R "$TMP/repo/tacz_rp" "$DEST/resource_packs/tacz_rp"
echo "Fetched TaCZLevi $REF matching behavior/resource packs to $DEST"
