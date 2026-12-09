#!/usr/bin/env python3
"""Assemble a LeviLauncher .levipack (a zip with a preload-native mod layout).

Layout produced:

    <mod-id>/manifest.json
    <mod-id>/lib<library>.so
    <mod-id>/data/gunpacks/...        (only when packs/gunpacks exists)
    <mod-id>/resources/minecraft_behavior_packs/<pack>/...
    <mod-id>/resources/minecraft_resource_packs/<pack>/...

The two `resources/minecraft_*_packs` trees are how a native mod ships Bedrock
content: LeviLauncher's BundledResourcePackInstaller discovers every pack under
them, and syncs it into the game's behavior_packs/ and resource_packs/ folders
before the game starts (the same thing LeviLamina does for the Windows port —
see xmake.lua in MRUIAW/TACZ-Bedrock, which copies packs/behavior_packs and
packs/resource_packs next to the built mod "that LeviLamina loads automatically").
"""
import argparse
import json
import os
import sys
import tempfile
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
    ap.add_argument("--license-file", default=None, help="project license to include in the package")
    ap.add_argument("--ui-notice-dir", default=None, help="directory containing touch-button provenance notices")
    ap.add_argument("--addon-packs-dir", default=None,
                    help="directory containing behavior_packs/ and resource_packs/ to bundle under "
                         "resources/minecraft_{behavior,resource}_packs")
    args = ap.parse_args()

    library = os.path.abspath(args.library)
    manifest = os.path.abspath(args.manifest)
    if not os.path.isfile(library):
        raise SystemExit("library not found: " + library)
    if not os.path.isfile(manifest):
        raise SystemExit("manifest not found: " + manifest)
    notices = []
    if args.license_file:
        notices.append((args.license_file, "LICENSE.txt"))
    if args.ui_notice_dir:
        notices.extend((os.path.join(args.ui_notice_dir, name), "touch-ui/" + name)
                       for name in ("NOTICE.md", "M17-NOTICE.txt"))
    for source, _ in notices:
        if not os.path.isfile(source):
            raise SystemExit("license or UI notice not found: " + source)

    entry = os.path.basename(library)
    out_dir = os.path.dirname(os.path.abspath(args.output))
    os.makedirs(out_dir, exist_ok=True)

    with zipfile.ZipFile(args.output, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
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
                biggest = (0, "")
                total = 0
                for dirpath, _dirnames, filenames in os.walk(packs):
                    for name in filenames:
                        full = os.path.join(dirpath, name)
                        rel = os.path.relpath(full, packs).replace(os.sep, "/")
                        zf.write(full, args.mod_id + "/data/gunpacks/" + rel)
                        count += 1
                        size = os.path.getsize(full)
                        total += size
                        if size > biggest[0]:
                            biggest = (size, rel)
                print("packaged %d gun pack file(s) (%.1f MiB raw, largest %s)."
                      % (count, total / (1024.0 * 1024.0), biggest[1]))
            else:
                print("no gunpacks directory at %s; mod will rely on external packs" % packs)

        # Everything the mod ships is copied out of the archive by LeviLauncher
        # (resources/ into the game's pack folders, data/gunpacks/ beside the mod).
        # A re-import only replaces files the manifest lists, so declare the folders.
        overwrite_folders = set()
        for source, name in notices:
            zf.write(source, args.mod_id + "/licenses/" + name)
        if notices:
            overwrite_folders.add("licenses")
        if args.addon_packs_dir:
            packs_root = os.path.abspath(args.addon_packs_dir)
            for kind, arc_root in (("behavior_packs", "minecraft_behavior_packs"),
                                   ("resource_packs", "minecraft_resource_packs")):
                src = os.path.join(packs_root, kind)
                if not os.path.isdir(src):
                    raise SystemExit("missing %s under %s" % (kind, packs_root))
                count = 0
                for entry in sorted(os.listdir(src)):
                    pack_dir = os.path.join(src, entry)
                    if not os.path.isdir(pack_dir):
                        continue
                    for dirpath, _dirnames, filenames in os.walk(pack_dir):
                        for name in filenames:
                            full = os.path.join(dirpath, name)
                            rel = os.path.relpath(full, pack_dir).replace(os.sep, "/")
                            zf.write(full, "%s/resources/%s/%s/%s"
                                     % (args.mod_id, arc_root, entry, rel))
                            count += 1
                overwrite_folders.add("resources/" + arc_root)
                print("packaged %d %s file(s)" % (count, kind))

        # Bundled gun packs are part of the same install: a re-import must refresh them
        # too, otherwise a newer default pack never reaches an existing install.
        if args.data_dir and os.path.isdir(os.path.join(args.data_dir, "gunpacks")):
            overwrite_folders.add("data/gunpacks")

        with open(manifest, "r", encoding="utf-8") as handle:
            document = json.load(handle)
        if overwrite_folders:
            declared = document.get("overwrite_folders")
            merged = set(declared) if isinstance(declared, list) else set()
            merged |= overwrite_folders
            document["overwrite_folders"] = sorted(merged)
            print("declared overwrite_folders: %s" % ", ".join(document["overwrite_folders"]))
        zf.writestr(args.mod_id + "/manifest.json",
                    json.dumps(document, indent=2, ensure_ascii=False) + "\n")

    size = os.path.getsize(args.output)
    print("wrote %s (%.1f KiB)" % (args.output, size / 1024.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
