#!/usr/bin/env python3
"""Assemble a LeviLauncher .levipack (a zip with a preload-native mod layout).

Layout produced:

    <mod-id>/manifest.json
    <mod-id>/lib<library>.so
    <mod-id>/data/gunpacks/...        (only when packs/gunpacks exists)
"""
import argparse
import os
import sys
import zipfile


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--library", required=True)
    ap.add_argument("--manifest", required=True)
    ap.add_argument("--mod-id", required=True)
    ap.add_argument("--output", required=True)
    ap.add_argument("--data-dir", default=None,
                    help="optional directory whose gunpacks/ folder is bundled as data/gunpacks")
    ap.add_argument("--catalog", default=None,
                    help="optional item catalog JSON bundled as data/tacz_item_catalog.json")
    args = ap.parse_args()

    library = os.path.abspath(args.library)
    manifest = os.path.abspath(args.manifest)
    if not os.path.isfile(library):
        raise SystemExit("library not found: " + library)
    if not os.path.isfile(manifest):
        raise SystemExit("manifest not found: " + manifest)

    entry = os.path.basename(library)
    out_dir = os.path.dirname(os.path.abspath(args.output))
    os.makedirs(out_dir, exist_ok=True)

    with zipfile.ZipFile(args.output, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        zf.write(manifest, args.mod_id + "/manifest.json")
        zf.write(library, args.mod_id + "/" + entry)

        if args.catalog:
            if not os.path.isfile(args.catalog):
                raise SystemExit("catalog not found: " + args.catalog)
            zf.write(args.catalog, args.mod_id + "/data/tacz_item_catalog.json")
            print("packaged item catalog %s" % args.catalog)

        if args.data_dir:
            packs = os.path.join(args.data_dir, "gunpacks")
            if os.path.isdir(packs):
                count = 0
                for dirpath, _dirnames, filenames in os.walk(packs):
                    for name in filenames:
                        full = os.path.join(dirpath, name)
                        rel = os.path.relpath(full, packs).replace(os.sep, "/")
                        zf.write(full, args.mod_id + "/data/gunpacks/" + rel)
                        count += 1
                print("packaged %d gun pack file(s)" % count)
            else:
                print("no gunpacks directory at %s; mod will rely on external packs" % packs)

    size = os.path.getsize(args.output)
    print("wrote %s (%.1f KiB)" % (args.output, size / 1024.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
