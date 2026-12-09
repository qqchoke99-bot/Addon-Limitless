#!/usr/bin/env python3
"""Package the Bedrock behavior/resource packs as importable .mcpack/.mcaddon.

Bedrock importable packages are plain zips:

  *.mcpack  -> one pack, its manifest.json at the zip root
  *.mcaddon -> one or more packs, each in its own folder at the zip root

The native .levipack only carries the gun-pack *data*; the behavior pack is what
declares the `tacz:*` items/blocks/entities and the resource pack is what gives
them icons, models, sounds and UI. Both have to be imported for the guns to show
up in game.
"""
import argparse
import os
import sys
import zipfile


def add_tree(zf, src_dir, arc_prefix):
    count = 0
    for dirpath, _dirnames, filenames in os.walk(src_dir):
        for name in filenames:
            full = os.path.join(dirpath, name)
            rel = os.path.relpath(full, src_dir).replace(os.sep, "/")
            zf.write(full, arc_prefix + rel)
            count += 1
    return count


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                    help="repository root")
    ap.add_argument("--out", default=None, help="output directory")
    args = ap.parse_args()

    root = os.path.abspath(args.root)
    out = os.path.abspath(args.out) if args.out else os.path.join(root, "build", "addon_packs")
    os.makedirs(out, exist_ok=True)

    bp = os.path.join(root, "packs", "behavior_packs", "tacz_bp")
    rp = os.path.join(root, "packs", "resource_packs", "tacz_rp")
    for label, path in (("behavior pack", bp), ("resource pack", rp)):
        if not os.path.isfile(os.path.join(path, "manifest.json")):
            raise SystemExit(f"{label} manifest not found: {path}")

    written = []

    with zipfile.ZipFile(os.path.join(out, "tacz_bp.mcpack"), "w",
                         zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        n = add_tree(zf, bp, "")
        print(f"tacz_bp.mcpack: {n} file(s)")
        written.append("tacz_bp.mcpack")

    with zipfile.ZipFile(os.path.join(out, "tacz_rp.mcpack"), "w",
                         zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        n = add_tree(zf, rp, "")
        print(f"tacz_rp.mcpack: {n} file(s)")
        written.append("tacz_rp.mcpack")

    with zipfile.ZipFile(os.path.join(out, "tacz_bedrock.mcaddon"), "w",
                         zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        nb = add_tree(zf, bp, "tacz_bp/")
        nr = add_tree(zf, rp, "tacz_rp/")
        print(f"tacz_bedrock.mcaddon: {nb} behavior + {nr} resource file(s)")
        written.append("tacz_bedrock.mcaddon")

    for name in written:
        size = os.path.getsize(os.path.join(out, name))
        print(f"wrote {name} ({size / 1024.0:.1f} KiB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
