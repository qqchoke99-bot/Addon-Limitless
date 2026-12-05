#!/usr/bin/env python3
"""Merge the gun pack's item-name keys into the resource pack's .lang files.

The native layer resolves a gun/ammo/attachment display name from
`tacz.gun.<id>.name` / `tacz.ammo.<id>.name` / `tacz.attachment.<id>.name`
(see src/core/items/ItemCatalog.cpp). The Windows port ships those keys inside
the pack's own `lang/` folder, which Bedrock cannot read; only `texts/*.lang`
of a loaded resource pack is consulted. So copy the keys across.

Only keys the pack actually defines are written, and existing RP entries win
(the RP is hand-written and may carry better translations). Locale file names
are normalised to Bedrock's lowercase form (`pl_PL` -> `pl_pl`).
"""
import argparse
import glob
import json
import os
import sys

NAME_PREFIXES = ("tacz.gun.", "tacz.ammo.", "tacz.attachment.")


def norm_locale(name):
    stem = os.path.splitext(os.path.basename(name))[0]
    return stem.lower()


def load_json(path):
    with open(path, encoding="utf-8") as fh:
        return json.load(fh)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack-lang", required=True, help="gun pack assets/<ns>/lang directory")
    ap.add_argument("--rp-texts", required=True, help="resource pack texts directory")
    ap.add_argument("--write", action="store_true",
                    help="rewrite texts/<locale>.lang in place (default: report only)")
    args = ap.parse_args()

    pack_lang_dir = os.path.abspath(args.pack_lang)
    rp_texts = os.path.abspath(args.rp_texts)
    if not os.path.isdir(pack_lang_dir):
        raise SystemExit("pack lang dir not found: " + pack_lang_dir)
    if not os.path.isdir(rp_texts):
        raise SystemExit("rp texts dir not found: " + rp_texts)

    pack_locales = {}
    for path in sorted(glob.glob(os.path.join(pack_lang_dir, "*.json"))):
        data = load_json(path)
        if not isinstance(data, dict):
            continue
        keys = {k: v for k, v in data.items()
                if isinstance(v, str) and k.startswith(NAME_PREFIXES)}
        if keys:
            pack_locales[norm_locale(path)] = (os.path.basename(path), keys)

    rp_locales = {}
    for path in sorted(glob.glob(os.path.join(rp_texts, "*.lang"))):
        rp_locales[norm_locale(path)] = path

    total = 0
    for locale in sorted(rp_locales):
        rp_path = rp_locales[locale]
        if locale not in pack_locales:
            print(f"{locale}: no pack lang file, skipped")
            continue
        src_name, keys = pack_locales[locale]

        with open(rp_path, encoding="utf-8") as fh:
            existing = {}
            order = []
            for line in fh:
                line = line.rstrip("\n")
                if not line or line.startswith("#") or "=" not in line:
                    continue
                k, _v = line.split("=", 1)
                if k not in existing:
                    order.append(k)
                existing[k] = line

        added = 0
        new_order = list(order)
        for k, v in keys.items():
            if k in existing:
                continue
            # .lang is line oriented: the pack JSON encodes line breaks as a real
            # newline, which would split the entry and corrupt every later key.
            v = v.replace("\r", " ").replace("\n", "\\n")
            new_order.append(k)
            existing[k] = f"{k}={v}"
            added += 1
        total += added
        print(f"{locale}: +{added} key(s) from {src_name} (RP now {len(new_order)})")

        if args.write and added:
            with open(rp_path, "w", encoding="utf-8") as fh:
                for k in new_order:
                    fh.write(existing[k] + "\n")

    print(f"total added: {total}")
    if not args.write:
        print("(dry run; pass --write to apply)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
