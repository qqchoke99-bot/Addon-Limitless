#!/usr/bin/env python3
"""Compare every pinned BedrockTools signature definition with the target ELF.

Read the separately downloaded source file; no code is executed. External labels
are leads, not proven function identities or permission to call target functions.
"""
import argparse
import hashlib
import re
from engine import Image, TEXT
from inspect_nbt_candidates import IMAGE_SHA256
from scan_upstream_signatures import find_matches


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('image')
    ap.add_argument('signatures_cpp')
    ap.add_argument('--output', required=True)
    args = ap.parse_args()
    image = Image(args.image)
    if hashlib.sha256(image.data).hexdigest() != IMAGE_SHA256:
        raise ValueError('target ELF hash mismatch')
    with open(args.signatures_cpp, encoding='utf-8') as f:
        source = f.read()
    definitions = re.findall(r'SignatureId::(\w+)\s*,\s*"([^"]*)"(?:\s*,\s*"([^"]+)"\s*,\s*(\d+))?', source)
    if not definitions:
        raise ValueError('no signature definitions found')
    lines = ['# Pinned BedrockTools signature comparison\n\n',
             'Source: [QYCottage/BedrockTools, MIT, commit b1cc163d2dca781bb2044183d2c7a20e38d70cdf]'
             '(https://github.com/QYCottage/BedrockTools/blob/b1cc163d2dca781bb2044183d2c7a20e38d70cdf/src/sdk/memory/Signatures.cpp). '
             'The labels are upstream claims, not proof of identity, function entry, receiver, ABI, or safe use. '
             'Patterns are compared byte-for-byte with `?` wildcards against the target `.text` at every byte alignment. '
             'A single hit is not proof of correctness. Results do not establish device-library identity. '
             'Where >20 hits exist, only the first 20 RVAs are displayed.\n\n',
             '| Upstream label | Pattern or RTTI slot | Hits | Matching `.text` RVAs |\n'
             '|:---|:---|---:|:---|\n']
    status = {'none': 0, 'unique': 0, 'multiple': 0, 'rtti': 0}
    for name, pattern, rtti, slot in definitions:
        if not pattern:
            desc = f'RTTI `{rtti}` slot `{slot}`' if rtti else 'empty pattern'
            lines.append(f'| `{name}` | {desc} | — | not scanned as bytes |\n')
            status['rtti'] += 1
            continue
        hits = find_matches(image.data, pattern, *TEXT)
        status['none' if not hits else 'unique' if len(hits) == 1 else 'multiple'] += 1
        shown = ', '.join(f'`0x{x:x}`' for x in hits[:20])
        if len(hits) > 20:
            shown += ', …'
        lines.append(f'| `{name}` | `{pattern}` | {len(hits)} | {shown or "—"} |\n')
    lines.insert(2, f'Definitions: {len(definitions)}; no byte match {status["none"]}, '
                 f'one byte match {status["unique"]}, multiple byte matches {status["multiple"]}, '
                 f'RTTI/empty {status["rtti"]}.\n\n')
    with open(args.output, 'w', encoding='utf-8') as f:
        f.write(''.join(lines))
    print(f'wrote {args.output}; {status}')


if __name__ == '__main__':
    main()
