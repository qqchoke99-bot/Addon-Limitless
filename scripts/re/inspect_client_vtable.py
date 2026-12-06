#!/usr/bin/env python3
"""Find ClientInstance primary vtable candidates using relative relocations.

The result is evidence about table layout, not proof of any function's ABI or lifetime.
Usage: python3 scripts/re/inspect_client_vtable.py libminecraftpe.so 0x9b7b338
"""
import argparse
import struct
from engine import Image

UPDATE_SLOT = 24
LAST_SLOT = 31
NAME = b"14ClientInstance\0"


def candidates(image, update):
    result = []
    if not image.is_text(update):
        return result
    # `relative` keys are loaded-image destinations, not offsets of Rela records.
    for destination, value in image.relative.items():
        if value != update or destination < (UPDATE_SLOT + 2) * 8:
            continue
        point = destination - UPDATE_SLOT * 8
        try:
            if image.pointer(point - 16) != 0:
                continue
            typeinfo = image.pointer(point - 8)
            name = image.pointer(typeinfo + 8)
            if image.data[name:name + len(NAME)] != NAME:
                continue
            slots = [image.pointer(point + i * 8) for i in range(LAST_SLOT + 1)]
        except (ValueError, IndexError, OverflowError, TypeError, struct.error):
            continue
        if all(image.is_text(fn) for fn in slots) and slots[UPDATE_SLOT] == update:
            result.append((point, typeinfo, slots[30], slots[31]))
    return sorted(set(result))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image")
    parser.add_argument("update", type=lambda value: int(value, 0))
    args = parser.parse_args()
    found = candidates(Image(args.image), args.update)
    print(f"ClientInstance primary-vtable candidates: {len(found)}")
    for point, typeinfo, slot30, slot31 in found:
        print(f"  address point={point:#x} typeinfo={typeinfo:#x} "
              f"slot30={slot30:#x} slot31={slot31:#x}")
    print("Diagnostic only: no accessor ABI or object lifetime is established.")
    return 0 if len(found) == 1 else 1


if __name__ == '__main__':
    raise SystemExit(main())
