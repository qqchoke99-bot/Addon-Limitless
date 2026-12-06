#!/usr/bin/env python3
"""Scan supplied BedrockTools signature definitions against the target ELF .text.

This is a reproducibility aid, not an engine resolver. It does not download code or
validate ELF structure; `engine.TEXT` describes the reference image only.
"""
import argparse
import re
from engine import Image, TEXT


def find_matches(data, pattern, start, end):
    parts = [None if s in ('?', '??') else int(s, 16) for s in pattern.split()]
    if not parts or all(b is None for b in parts):
        raise ValueError('signature must contain fixed bytes')
    # Use the longest fixed run as a fast prefilter, then check the complete pattern.
    runs = [(len(m.group()), m.start()) for m in re.finditer(r'[^?]+', ''.join('?' if b is None else 'x' for b in parts))]
    length, offset = max(runs)
    needle = bytes(parts[offset:offset + length])
    hits = []
    pos = data.find(needle, start + offset, end)
    while pos != -1:
        base = pos - offset
        if base >= start and base + len(parts) <= end and all(
            b is None or data[base + i] == b for i, b in enumerate(parts)
        ):
            hits.append(base)
        pos = data.find(needle, pos + 1, end)
    return hits


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image')
    parser.add_argument('signatures_cpp')
    args = parser.parse_args()
    image = Image(args.image)
    with open(args.signatures_cpp, encoding='utf-8') as f:
        source = f.read()
    ok = True
    for name, expected in [('ClientInstanceUpdate', 0x9b7b338),
                           ('ClientInstanceGetLocalPlayer', 0x9b7f6d0),
                           ('ItemStackBaseGetRawNameId', 0x10776198),
                           ('ItemStackBaseGetDamageValue', 0x11a1a6c0),
                           ('ItemStackBaseLoadItem', 0x10778784)]:
        matches = re.findall(r'SignatureId::' + name + r'\s*,\s*"([^"]+)"', source)
        if len(matches) != 1:
            raise ValueError(f'expected one definition for {name}, found {len(matches)}')
        hits = find_matches(image.data, matches[0], *TEXT)
        print(f'{name}: {len(hits)} match(es): ' + ', '.join(hex(h) for h in hits))
        ok &= hits == [expected]
    return 0 if ok else 1


if __name__ == '__main__':
    raise SystemExit(main())
