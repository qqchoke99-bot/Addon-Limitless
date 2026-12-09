#!/usr/bin/env python3
"""Print bounded instruction windows at selected upstream-labeled pattern hits.

Input is the catalog output, not an assertion that a match is a function entry.
"""
import argparse
import hashlib
import re
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN
from engine import Image
from inspect_nbt_candidates import IMAGE_SHA256

LEADS = '''NormalTick ClientInstanceUpdate ClientInstanceGetLocalPlayer
LocalPlayerApplyTurnDelta GetFov UpdatePlayerFromCamera MinecraftInputHandler
RenderLevel ItemInHandRendererRenderFirstPerson MinecraftUIRenderContextDrawText
BlockSourceGetBlock GameModeUseItem GameModeAttack
LoopbackPacketSenderSendToServer ClientInstanceGetPacketSender MinecraftPacketsCreatePacket
ClientNetworkHandlerHandleText ClientNetworkHandlerHandleSetTitle LocalPlayerChangeDimension
ItemStackBaseGetRawNameId ItemStackBaseLoadItem NbtTreeFind'''.split()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('image')
    p.add_argument('catalog')
    p.add_argument('--output', required=True)
    args = p.parse_args()
    img = Image(args.image)
    if hashlib.sha256(img.data).hexdigest() != IMAGE_SHA256:
        raise ValueError('target ELF hash mismatch')
    with open(args.catalog, encoding='utf-8') as f:
        data = f.read()
    dis = Cs(CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN)
    out = ['# Bounded instruction excerpts at selected upstream leads\n\n',
           'Each excerpt begins at a byte-pattern hit, not necessarily a function entry. '
           'Only the first 48 bytes are shown; branches, early returns, thunks and fallthrough '
           'may make later instructions unrelated. Disassembly alone does not prove behavior.\n\n']
    for name in LEADS:
        match = re.search(r'^\| `' + re.escape(name) + r'` \| .*? \| 1 \| `0x([0-9a-f]+)` \|$', data, re.M)
        if not match:
            continue
        addr = int(match.group(1), 16)
        out.append(f'## `{name}` — hit `0x{addr:x}`\n\n```asm\n')
        for ins in dis.disasm(img.read_vaddr(addr, 48), addr):
            out.append(f'{ins.address:08x}  {ins.bytes.hex(" "):11s}  {ins.mnemonic:8s} {ins.op_str}\n')
        out.append('```\n\n')
    with open(args.output, 'w', encoding='utf-8') as f:
        f.write(''.join(out))
    print(f'wrote {args.output}')


if __name__ == '__main__':
    main()
