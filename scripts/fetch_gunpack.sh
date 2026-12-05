#!/bin/sh
# Fetch the TaCZ default gun pack used by the host tests and by the packaged
# mod. The upstream repository is the canonical source; the pack is too large
# to keep in this repository, so it is downloaded on demand.
set -eu

DEST="${1:-packs/gunpacks/tacz_default_gun}"
REPO="${TACZ_PACK_REPO:-https://github.com/MRUIAW/TACZ-Bedrock.git}"
REF="${TACZ_PACK_REF:-v1.2.0-beta.1}"

if [ -f "$DEST/gunpack.meta.json" ]; then
    echo "gun pack already present at $DEST"
    exit 0
fi

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

echo "fetching $REPO ($REF, sparse packs/gunpacks) ..."
git clone --depth 1 --filter=blob:none --sparse "$REPO" "$TMP/src"
git -C "$TMP/src" sparse-checkout set packs/gunpacks/tacz_default_gun

mkdir -p "$(dirname "$DEST")"
mv "$TMP/src/packs/gunpacks/tacz_default_gun" "$DEST"
echo "installed gun pack at $DEST"
