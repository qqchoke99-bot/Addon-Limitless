#!/usr/bin/env python3
"""Inspect relocated pointers in the 26.62 image.

--slots BASE COUNT reads 8-byte pointer words from BASE. It does not establish
that BASE is a vtable address point or determine any function signature.
"""
import argparse
import sys

from engine import Image

def _describe(image: Image, base: int, count: int) -> None:
    print(f"pointer words @ {base:#x}")
    for i in range(count):
        address = base + i * 8
        value = image.pointer(address)
        kind = "text" if image.is_text(value) else "not text"
        print(f"  idx {i:3d}  word {address:#010x}  value {value:#012x} [{kind}]")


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
