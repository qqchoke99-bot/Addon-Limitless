#!/usr/bin/env python3
"""Offline, non-calling ItemStack/CompoundTag candidate inspection for 26.62.01.

Requires a separately supplied, matching target ELF. Exact code windows and the
ItemStack::_loadItem call sites are evidence, not validated callable ABI signatures.
No game content is redistributed by this script.
"""
import argparse
import hashlib
import struct

from engine import Image, TEXT

IMAGE_SHA256 = '4de40e1dcbbca6d4773af57fa6753afd991b95878bc5d51dcceaebf0d65283d8'
WINDOWS = (
    ('presence lookup candidate', 0x11ba1ff4, '4c675acf60d2ef4b9f2d5670231a9e00e561e0ab852d6df6379f7c385706d53d'),
    ('tag lookup candidate', 0x11ba20b8, 'ca98de4120e9369f11e235fff05f69835966f7b678a6e76c4df09a3858ff0cb5'),
    ('byte value candidate', 0x11ba2388, '83012eb8f0c86452b8eae0129f54b9c4b55775737ba1fbd189b4102ee07edaed'),
    ('short value candidate', 0x11ba2484, 'd93f147b10064b9bf2cf9647558d3ba066d8f74e0f13410beaeaaeb9e93571ff'),
    ('int value candidate', 0x11ba2580, '03788ce65e044999adadbf87baa8a7e9667bd3258e9cd9bb5a6064c72469770b'),
    ('float value candidate', 0x11ba2778, '1c589cbbf007701b647b20f7741501fa2e4c32c0bb2eee06843337cc543aa93c'),
    ('string value candidate', 0x11ba2874, 'abc19984a6a4302a67954630fd51f689a002a20322076108b064ec2fb7b9c9e3'),
)
# These calls were manually inspected in the candidate ItemStackBase::_loadItem.
CALLS = ((0x107787d0, 0x11ba2484), (0x107787f0, 0x11ba1ff4),
         (0x10778808, 0x11ba2874), (0x1077882c, 0x11ba20b8))


def bl_target(instruction, pc):
    """Decode AArch64 BL's signed immediate; reject all non-BL instructions."""
    if instruction & 0xfc000000 != 0x94000000:
        raise ValueError('not an AArch64 BL instruction')
    imm = instruction & 0x03ffffff
    if imm & 0x02000000:
        imm -= 0x04000000
    return pc + imm * 4


def inspect(data):
    if hashlib.sha256(data).hexdigest() != IMAGE_SHA256:
        raise ValueError('image SHA-256 does not match the studied 26.62.01 image')
    for name, address, digest in WINDOWS:
        window = data[address:address + 80]
        if len(window) != 80 or hashlib.sha256(window).hexdigest() != digest:
            raise ValueError(f'{name} code window mismatch')
        if data.count(window, *TEXT) != 1:
            raise ValueError(f'{name} code window is not unique in text')
        print(f'{name}: {address:#x} (unique exact 80-byte window)')
    for site, target in CALLS:
        word, = struct.unpack_from('<I', data, site)
        if bl_target(word, site) != target:
            raise ValueError(f'call target mismatch at {site:#x}')
        print(f'candidate _loadItem call: {site:#x} -> {target:#x}')
    for address, name in ((0x24e7bd5, b'Damage\0'), (0x25b9a84, b'Name\0'), (0x26131df, b'id\0')):
        if data[address:address + len(name)] != name:
            raise ValueError(f'call-site string mismatch at {address:#x}')
    print('Names, signatures, memory lifetime and mutation ABI remain unverified; do not call.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image')
    args = parser.parse_args()
    inspect(Image(args.image).data)


if __name__ == '__main__':
    main()
