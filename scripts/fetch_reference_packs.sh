#!/bin/sh
# Fetch the Java TACZ reference packs the upstream test suite is written against.
#
#   * the gun pack, models and textures come from the Java release tags
#     (1.1.8-release = 54 guns, 1.2.0-forge-mc1.20.1 = 70 guns);
#   * the lang files come from the Java default branch, which is what
#     resources/tacz/lang was synced from, plus four Bedrock-port-only
#     ocular-config keys that the Java tree does not have.
#
# These are inputs, not sources, so they are downloaded on demand and kept out of
# git. See scripts/fetch_gunpack.sh for the Bedrock pack that ships with the mod.
set -eu

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST_ROOT="${1:-_reference}"
REPO="${TACZ_JAVA_REPO:-https://github.com/MCModderAnchor/TACZ.git}"
LANG_REF="${TACZ_JAVA_LANG_REF:-1.20.1}"

fetch_pack() {
    ref="$1"   # git tag
    dest="$2"  # directory that must contain tacz_default_gun

    if [ ! -d "$dest/tacz_default_gun/data" ]; then
        tmp="$(mktemp -d)"
        trap 'rm -rf "$tmp"' EXIT

        echo "fetching $REPO ($ref, sparse tacz_default_gun) ..."
        git clone --depth 1 --branch "$ref" --filter=blob:none --sparse "$REPO" "$tmp/src"
        git -C "$tmp/src" sparse-checkout set \
            src/main/resources/assets/tacz/custom/tacz_default_gun \
            src/main/resources/assets/tacz/models \
            src/main/resources/assets/tacz/textures

        assets="$tmp/src/src/main/resources/assets/tacz"
        mkdir -p "$dest/src/main/resources/assets/tacz/custom"
        cp -r "$assets/custom/tacz_default_gun" "$dest/src/main/resources/assets/tacz/custom/"
        for extra in models textures; do
            if [ -d "$assets/$extra" ]; then
                rm -rf "$dest/src/main/resources/assets/tacz/$extra"
                cp -r "$assets/$extra" "$dest/src/main/resources/assets/tacz/"
            fi
        done
        echo "installed reference pack at $dest"
    else
        echo "reference pack already present at $dest"
    fi

    install_lang "$dest"
}

# resources/tacz/lang is the source of truth for the embedded lang. The Java default
# branch matches it except for four Bedrock-port-only ocular config keys.
install_lang() {
    dest="$1"
    tmp="$(mktemp -d)"
    trap 'rm -rf "$tmp"' EXIT

    echo "fetching Java lang ($REPO $LANG_REF) ..."
    git clone --depth 1 --branch "$LANG_REF" --filter=blob:none --sparse "$REPO" "$tmp/lang"
    git -C "$tmp/lang" sparse-checkout set src/main/resources/assets/tacz/lang

    src="$tmp/lang/src/main/resources/assets/tacz/lang"
    [ -d "$src" ] || { echo "no lang directory at $LANG_REF"; return 0; }

    target="$dest/src/main/resources/assets/tacz/lang"
    rm -rf "$target"
    mkdir -p "$(dirname "$target")"
    cp -r "$src" "$target"

    python3 - "$target" "$REPO_ROOT/resources/tacz/lang" <<'PY'
import json, os, sys
target, embedded = sys.argv[1], sys.argv[2]
keys = [
    "config.tacz.client.render.ocular_inflate_enable",
    "config.tacz.client.render.ocular_inflate_enable.desc",
    "config.tacz.client.render.ocular_inflate",
    "config.tacz.client.render.ocular_inflate.desc",
]
for name in sorted(os.listdir(target)):
    if not name.endswith(".json"):
        continue
    emb_path = os.path.join(embedded, name)
    if not os.path.exists(emb_path):
        continue
    with open(os.path.join(target, name)) as fh:
        data = json.load(fh)
    with open(emb_path) as fh:
        emb = json.load(fh)
    changed = False
    for key in keys:
        if key in emb and key not in data:
            data[key] = emb[key]
            changed = True
    if changed:
        with open(os.path.join(target, name), "w") as fh:
            json.dump(data, fh, ensure_ascii=False, indent=2)
PY
}

fetch_pack "1.1.8-release" "$DEST_ROOT/TACZ-1.1.8"
fetch_pack "1.2.0-forge-mc1.20.1" "$DEST_ROOT/TACZ-1.2.0"
