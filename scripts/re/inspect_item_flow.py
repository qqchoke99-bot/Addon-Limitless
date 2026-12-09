#!/usr/bin/env python3
"""Verify offline held-item and userdata evidence in the studied 26.62 ELF.

No engine code is executed. Names and object ownership remain hypotheses. This
script requires the separately obtained exact image and uses only Python stdlib.
"""
import argparse
import hashlib
import struct

from engine import Image, TEXT
from inspect_nbt_candidates import IMAGE_SHA256, bl_target

# Image-specific anchors, not generic signatures or permission to call these sites.
WINDOWS = (
    ('held-item virtual call into raw-name candidate', 0x0af6188c, 56,
     '6ecfb7dbece7becb2e19866ecf545012d0c34e62f2b5d185f996070a54118773'),
    ('raw-name aggregate return candidate', 0x10776198, 104,
     '831d29318501cabf557d0b725a0e164d6729187a93a27d4e58a48aabbdccbf42'),
    ('userdata ownership-transfer candidate', 0x1076e614, 108,
     'ad27cebbc5d48f21a8207e3b31b2bb8709519a582522d94e2eac5a037e4f83cb'),
    ('stack destructor candidate', 0x1077f46c, 116,
     '320fae632ca56e7255ede1e7d2f61e672a32855ac46514beb3d425bf923aa724'),
    ('compound child lookup candidate', 0x11ba2afc, 128,
     '9239b5cb9cfcb96a37a8610ab9f123ea892ca4277abbaf0cd27a71c605c739c4'),
    ('independent raw-name caller', 0x090e30c4, 44,
     '66b5b60ebd9ad7a1dfa628225a684198c972d483b47b3dc40cc33f29b38cfb9d'),
    ('carried-item virtual implementation', 0x1020287c, 44,
     '4da842b74dc2a3e3ddd6996b35f93dee14e1263b40fa2f51b039822d1fe533f2'),
    ('Inventory slot-8 candidate', 0x10084ffc, 56,
     '6691e3a1596e07336043fd8155d2fb5eeea41a0def2d1afbe5f21514daaa4cf8'),
    ('PlayerUIContainer slot-8 candidate', 0x0fefc01c, 56,
     'c569c4fba1af3b9f6f594645c112588f97f68921ab29daf5141d5f6296d5e3f9'),
    ('Inventory slot-14 change-path candidate', 0x101e584c, 424,
     'e4dd3be3e0330d6c24fc72221ef4497dc5cb20524a7cb2110fac81a826174e43'),
)
CALLS = (
    (0x0af618a0, 0x10776198),
    (0x090e30cc, 0x10776198),
    (0x107761d8, 0x135d46f0),
    (0x107761f0, 0x135d46f0),
    (0x1076e678, 0x11ba2afc),
    (0x101e59f0, 0x1008b938),
)
STRING_ASSIGN = '_ZNSt6__ndk112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEaSERKS5_'


def plt_slot(data, pc):
    """Decode an AArch64 ADRP x16; LDR x17,[x16,#imm] PLT entry."""
    adrp, ldr, add, branch = struct.unpack_from('<IIII', data, pc)
    if (adrp & 0x9f00001f) != 0x90000010:
        raise ValueError('not ADRP x16')
    if (ldr & 0xffc003ff) != 0xf9400211:
        raise ValueError('not LDR x17,[x16,#imm]')
    if (add & 0xffc003ff) != 0x91000210 or branch != 0xd61f0220:
        raise ValueError('unexpected PLT add/branch')
    imm = ((adrp >> 5) & 0x7ffff) << 2 | ((adrp >> 29) & 3)
    if imm & (1 << 20):
        imm -= 1 << 21
    offset = ((ldr >> 10) & 0xfff) * 8
    if ((add >> 10) & 0xfff) != offset:
        raise ValueError('PLT load and add offsets differ')
    return (pc & ~0xfff) + (imm << 12) + offset


def plt_import(data, slot):
    """Find the dynamic symbol named by a .rela.plt relocation for slot."""
    if len(data) < 64 or data[:6] != b'\x7fELF\x02\x01':
        raise ValueError('expected little-endian ELF64')
    shoff = struct.unpack_from('<Q', data, 0x28)[0]
    entsize, count, names_index = struct.unpack_from('<HHH', data, 0x3a)
    if entsize < 64 or not count or names_index >= count or shoff + entsize * count > len(data):
        raise ValueError('invalid section headers')
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * entsize) for i in range(count)]

    def section_bytes(section):
        offset, size = section[4:6]
        if offset > len(data) or size > len(data) - offset:
            raise ValueError('section out of file bounds')
        return data[offset:offset + size]

    def string_at(table, offset):
        if offset >= len(table):
            raise ValueError('string offset out of bounds')
        end = table.find(b'\0', offset)
        if end < 0:
            raise ValueError('unterminated string')
        return table[offset:end].decode('utf-8')

    names = section_bytes(sections[names_index])
    named = {string_at(names, s[0]): s for s in sections}
    try:
        rel = named['.rela.plt']
        if rel[1] != 4 or rel[6] >= count or rel[9] != 24:
            raise ValueError('unexpected PLT relocations')
        sym = sections[rel[6]]
        if sym[1] != 11 or sym[6] >= count or sym[9] != 24:
            raise ValueError('unexpected dynamic symbols')
        symbols = section_bytes(sym)
        strings = section_bytes(sections[sym[6]])
        relocations = section_bytes(rel)
    except KeyError as e:
        raise ValueError('missing required ELF section') from e
    if len(relocations) % 24:
        raise ValueError('truncated PLT relocation table')
    matches = []
    for address, info, _addend in struct.iter_unpack('<QQq', relocations):
        if address != slot:
            continue
        if (info & 0xffffffff) != 1026:  # R_AARCH64_JUMP_SLOT
            raise ValueError('unexpected relocation type')
        index = info >> 32
        if index * 24 + 24 > len(symbols):
            raise ValueError('symbol index out of bounds')
        name_offset = struct.unpack_from('<I', symbols, index * 24)[0]
        matches.append(string_at(strings, name_offset))
    if len(matches) != 1:
        raise ValueError('expected exactly one PLT slot relocation')
    return matches[0]


def inspect(image):
    data = image.data
    if hashlib.sha256(data).hexdigest() != IMAGE_SHA256:
        raise ValueError('image SHA-256 does not match the studied image')
    for name, address, size, digest in WINDOWS:
        window = data[address:address + size]
        if len(window) != size or hashlib.sha256(window).hexdigest() != digest:
            raise ValueError(f'{name}: code window mismatch')
        if data.count(window, *TEXT) != 1:
            raise ValueError(f'{name}: code window not unique in .text')
        print(f'{name}: {address:#x}, unique {size}-byte window')
    for site, target in CALLS:
        word, = struct.unpack_from('<I', data, site)
        if bl_target(word, site) != target:
            raise ValueError(f'unexpected BL target at {site:#x}')
        print(f'BL {site:#x} -> {target:#x}')
    # The call chain is in this LocalPlayer primary table, not just a nearby
    # code sequence. All reads use relocation addends, not raw vtable bytes.
    point = 0x139f74e0
    for slot, target in ((78, 0x1020287c), (192, 0x0af6175c)):
        if image.pointer(point + 8 * slot) != target:
            raise ValueError(f'LocalPlayer slot {slot} mismatch')
        print(f'LocalPlayer address point {point:#x}: slot {slot} -> {target:#x}')
    for name, point, typeinfo, target in (
        (b'9Inventory', 0x13d43160, 0x13d43c20, 0x10084ffc),
        (b'17PlayerUIContainer', 0x13d07750, 0x13d07b58, 0x0fefc01c),
    ):
        name_addr = image.pointer(typeinfo + 8)
        if (image.pointer(point - 16) != 0 or image.pointer(point - 8) != typeinfo or
                image.read_vaddr(name_addr, len(name) + 1) != name + b'\0' or
                image.pointer(point + 8 * 8) != target):
            raise ValueError(f'{name.decode()}: unexpected primary table or slot')
        print(f'{name.decode()} primary address point {point:#x}: slot 8 -> {target:#x}')
    # This short forwarding thunk also appears elsewhere; use its table anchor,
    # not a false claim of a unique 16-byte signature.
    if data[0x101e583c:0x101e584c] != bytes.fromhex('080040f9e3031f2a043940f980001fd6'):
        raise ValueError('Inventory slot-13 forwarding thunk mismatch')
    for slot, target in ((13, 0x101e583c), (14, 0x101e584c)):
        if image.pointer(0x13d43160 + 8 * slot) != target:
            raise ValueError(f'Inventory slot {slot} mismatch')
        print(f'Inventory slot {slot} -> {target:#x} (change path, not verified callable)')
    if image.pointer(0x13d93b38) != 0x13d95db8 or image.pointer(0x13d93b40) != 0x1077f46c:
        raise ValueError('ItemStackBase destructor vtable anchor mismatch')
    if data[0x342c469:0x342c475] != b'chargedItem\0':
        raise ValueError('userdata call-site string mismatch')
    slot = plt_slot(data, 0x135d46f0)
    symbol = plt_import(data, slot)
    if symbol != STRING_ASSIGN:
        raise ValueError('unexpected PLT import for raw-name string assignment')
    print(f'raw-name PLT {0x135d46f0:#x} -> slot {slot:#x} -> {symbol}')
    print('Static corroboration only: thread, lifetime, C++ runtime and mutation ABI remain unverified.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image')
    args = parser.parse_args()
    inspect(Image(args.image))


if __name__ == '__main__':
    main()
