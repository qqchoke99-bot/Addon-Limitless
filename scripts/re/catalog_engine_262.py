#!/usr/bin/env python3
"""Create a static, image-specific RTTI/vtable/signature catalog as Markdown.

Requires pyahocorasick (unicode build) and the separately obtained exact ELF.
No target code is executed. An exact byte match, vtable-like pattern, or EH frame
entry is not proof of C++ semantics, runtime receiver, ABI, lifetime or authority.
"""
import argparse
import collections
import hashlib
import struct

from engine import Image, TEXT
from inspect_nbt_candidates import IMAGE_SHA256

CLASSES = """ClientInstance IClientInstance LocalPlayer Player ServerPlayer
PlayerInventory Inventory PlayerUIContainer Container SimpleContainer ItemStack ItemStackBase
CompoundTag BlockSource IBlockSource Level ClientLevel ServerLevel Actor Mob ScreenView
InGamePlayScreen LevelRendererPlayer LevelRenderer ItemRenderer ItemInHandRenderer
MinecraftUIRenderContext GuiData Packet PacketSender LoopbackPacketSender MinecraftPackets
CommandRequestPacket ScriptEventCommand InventoryTransactionPacket ItemStackRequestPacket
ItemStackResponsePacket InventoryContentPacket InventorySlotPacket PlayerAuthInputPacket
MovePlayerPacket ActorSkeletalAnimationPlayer ClientNetworkSystem ServerNetworkHandler
MinecraftInputHandler ClientMoveInputHandler VanillaInputHandler GameRenderer ActorRenderer
SoundEngine ProjectileSystem TextPacket SetTitlePacket""".split()

RODATA = (0x2419f40, 0x3786034)
RELRO = (0x1368aff0, 0x13f953c0)  # VA, not file offset
EH_HDR = (0x40f7d28, 0x60ac9c)
PATTERN_BYTES = 24


def find_class_names(img):
    """Find standalone unqualified Itanium name strings in rodata."""
    result = collections.defaultdict(list)
    for name in CLASSES:
        needle = (str(len(name)) + name).encode() + b'\0'
        pos = RODATA[0]
        while True:
            pos = img.data.find(needle, pos, RODATA[1])
            if pos < 0:
                break
            if pos == RODATA[0] or img.data[pos - 1] == 0:
                result[pos].append(name)  # rodata file offset == VA on this image
            pos += 1
    return result


def find_tables(img):
    names = find_class_names(img)
    name_to_types = collections.defaultdict(list)
    for off, value in img.relative.items():
        if value in names and RELRO[0] <= off - 8 < RELRO[1]:
            for name in names[value]:
                name_to_types[name].append(off - 8)
    type_names = collections.defaultdict(set)
    for name, addresses in name_to_types.items():
        for address in addresses:
            type_names[address].add(name)
    found = collections.defaultdict(list)
    for off, value in img.relative.items():
        if value not in type_names or not RELRO[0] <= off < RELRO[1]:
            continue
        try:
            # Itanium-like primary header: offset-to-top=0, relocated typeinfo,
            # then at least two words pointing into executable .text.
            if img.pointer(off - 8) != 0:
                continue
            point = off + 8
            if not all(img.is_text(img.pointer(point + i * 8)) for i in range(2)):
                continue
            slots = []
            for i in range(1024):
                try:
                    fn = img.pointer(point + i * 8)
                except (ValueError, struct.error):
                    break  # symbol-dependent relocation or non-file-backed slot
                if not img.is_text(fn):
                    break
                slots.append(fn)
            for name in type_names[value]:
                found[name].append((value, point, slots))
        except (ValueError, struct.error):
            continue
    return name_to_types, found


def frame_entries(img):
    # The exact image uses DW_EH_PE_pcrel|sdata4, udata4 count, and
    # datarel|sdata4 table entries. Refuse to silently parse a different format.
    base, length = EH_HDR
    hdr = img.read_vaddr(base, length)
    if hdr[:4] != bytes((1, 0x1b, 0x03, 0x3b)):
        raise ValueError('unexpected .eh_frame_hdr encoding')
    count = struct.unpack_from('<I', hdr, 8)[0]
    if 12 + count * 8 > len(hdr):
        raise ValueError('truncated .eh_frame_hdr table')
    entries = set()
    for i in range(count):
        fn, _fde = struct.unpack_from('<ii', hdr, 12 + i * 8)
        entries.add(base + fn)
    return count, entries


def count_patterns(img, patterns):
    """Count overlapping exact windows in .text via a chunked Aho-Corasick scan."""
    try:
        import ahocorasick
    except ImportError as exc:
        raise SystemExit('install pyahocorasick to run this offline catalog') from exc
    if not ahocorasick.unicode:
        raise SystemExit('expected unicode pyahocorasick build')
    automaton = ahocorasick.Automaton()
    for pattern in patterns:
        automaton.add_word(pattern.decode('latin1'), pattern)
    automaton.make_automaton()
    counts = collections.Counter()
    chunk_size = 4 * 1024 * 1024
    for start in range(TEXT[0], TEXT[1], chunk_size):
        end = min(TEXT[1], start + chunk_size)
        overlap = max(TEXT[0], start - PATTERN_BYTES + 1)
        text = img.data[overlap:end].decode('latin1')
        for end_index, pattern in automaton.iter(text):
            hit = overlap + end_index - len(pattern) + 1
            # Assign cross-boundary matches to the chunk containing the last byte.
            if hit + len(pattern) - 1 >= start:
                counts[pattern] += 1
    return counts


def build_catalog(img):
    if hashlib.sha256(img.data).hexdigest() != IMAGE_SHA256:
        raise ValueError('unexpected ELF SHA-256; refusing target-specific catalog')
    names, tables = find_tables(img)
    fn_set = sorted({fn for records in tables.values() for _, _, slots in records for fn in slots})
    patterns = {fn: img.read_vaddr(fn, PATTERN_BYTES) for fn in fn_set}
    counts = count_patterns(img, set(patterns.values()))
    frame_count, frames = frame_entries(img)
    return names, tables, patterns, counts, frame_count, frames


def render(img):
    names, tables, patterns, counts, frame_count, frames = build_catalog(img)
    labels = {fn: f'S{i:04d}' for i, fn in enumerate(sorted(patterns), 1)}
    out = ['# Automated target-image vtable and exact-byte catalog\n\n',
           'Generated by `scripts/re/catalog_engine_262.py` from the exact SHA-256-matched image. '
           'This is a targeted inventory, **not all game functions**. Each table is an '
           'RTTI/name/zero-offset/first-two-code-pointer candidate, not a proven C++ type or callable ABI. '
           'Slots are a contiguous prefix until the first word outside `.text` (or the 1024-slot cap); '
           'later entries, alternate tables, virtual-base metadata and symbol-relocated slots are not covered.\n\n',
           f'`.eh_frame_hdr` declares {frame_count:,} entries; membership below only says an '
           'address occurs in that table. Absence does not prove it is not a function. '
           'Windows can cross short thunks or function boundaries. Pattern counts are byte-aligned '
           'exact occurrences in `.text` only, **not** loaded/patched memory or semantic identity.\n\n']
    for name in CLASSES:
        out.append(f'## `{name}`\n\n')
        records = tables.get(name, [])
        if not records:
            status = 'typeinfo-like relocation found, but no matching primary table' if names.get(name) else 'no matching standalone typeinfo name/relocation found'
            out.append(status + '; this is not proof of absence.\n\n')
            continue
        for typeinfo, point, slots in records:
            out.append(f'Typeinfo candidate `{typeinfo:#x}`, address point `{point:#x}`; '
                       f'{len(slots)} contiguous `.text` entries.\n\n')
            out.append('| Slot | Target RVA | Window |\n|---:|---:|:---|\n')
            for i, fn in enumerate(slots):
                out.append(f'| {i} | `0x{fn:x}` | {labels[fn]} |\n')
            out.append('\n')
    out.append('## Exact 24-byte windows\n\n')
    out.append('`EH` means the address is listed as a function start in `.eh_frame_hdr`; '
               '`hits` counts matching windows anywhere in `.text`, including unaligned byte offsets. '
               'None are verified callable signatures.\n\n')
    out.append('| ID | RVA | EH | Hits | Exact bytes (hex) |\n|:---|---:|:---:|---:|:---|\n')
    for fn in sorted(patterns):
        data = patterns[fn]
        out.append(f'| {labels[fn]} | `0x{fn:x}` | {"yes" if fn in frames else "no"} '
                   f'| {counts[data]} | `{data.hex(" ")}` |\n')
    out.append('\n')
    return ''.join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image')
    parser.add_argument('--output', required=True)
    args = parser.parse_args()
    doc = render(Image(args.image))
    with open(args.output, 'w', encoding='utf-8') as out:
        out.write(doc)
    print(f'wrote {args.output} ({len(doc):,} characters)')


if __name__ == '__main__':
    main()
