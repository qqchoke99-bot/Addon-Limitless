#!/usr/bin/env python3
"""Locate a class vtable in the 26.62 image, or dump a known slot table.

Usage:
    findvtable.py <image> <MangledName>          # vtables whose typeinfo is <name>
    findvtable.py <image> --slots <base> <n>     # dump n slot records from a table base
    findvtable.py <image> --find <function-rva>  # record whose fn == rva

A slot record is 24 bytes: {fn, token, tag=0x403}. `token` is the address point, and after
relocation that address holds `fn`. See docs/ENGINE-LAYOUT-26.62.md.
"""
import argparse
import sys

from engine import Image

SLOT_SIZE = 24
SLOT_TAG = 0x403


def _describe(image: Image, base: int, count: int) -> None:
    print(f"slot table @ file {base:#x}")
    for i in range(count):
        record = base + i * SLOT_SIZE
        fn, token, tag = (image.pointer(record + k * 8) for k in range(3))
        if fn == 0 and token == 0:
            break
        flag = "" if tag == SLOT_TAG else f"   <- tag {tag:#x} (not a slot record?)"
        kind = "text" if image.is_text(fn) else "NOT TEXT"
        print(f"  idx {i:3d}  record {record:#010x}  fn {fn:#012x} [{kind}]  "
              f"token {token:#012x}{flag}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("name", nargs="?")
    ap.add_argument("--slots", nargs=2, metavar=("BASE", "COUNT"))
    ap.add_argument("--find", metavar="RVA")
    args = ap.parse_args()

    image = Image(args.image)

    if args.find:
        target = int(args.find, 0)
        hits = image.slots_referencing(target)
        print(f"relocated words with value {target:#x}: {len(hits)}")
        for off in hits:
            print(f"  file {off:#x}")
        return 0

    if args.slots:
        _describe(image, int(args.slots[0], 0), int(args.slots[1], 0))
        return 0

    if not args.name:
        ap.error("either a class name, --slots or --find is required")
    typeinfo = image.typeinfo_for(args.name)
    if typeinfo is None:
        print(f"no typeinfo for {args.name}", file=sys.stderr)
        return 1
    print(f"typeinfo for {args.name} at {typeinfo:#x}")
    for off in image.slots_referencing(typeinfo):
        print(f"  referenced at file {off:#x}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
