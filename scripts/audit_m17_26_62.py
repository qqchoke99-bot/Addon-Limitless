#!/usr/bin/env python3
"""Offline comparison of M17 anchor bytes against the supplied 26.62 ELF.

This is an image-evidence report, not an ABI/lifetime/gameplay validation. It
never loads, hooks, calls or mutates the game. The ELF is not redistributed.
"""
import argparse
import hashlib
import json
import re
from pathlib import Path

SHA256 = "4de40e1dcbbca6d4773af57fa6753afd991b95878bc5d51dcceaebf0d65283d8"
SOURCE = Path(__file__).resolve().parents[1] / "src/m17/src/EngineAnchors.cpp"
ANCHOR = re.compile(
    r'constexpr AnchorSpec\s+(\w+)\s*\{\s*"([^"]+)",\s*(0x[\da-fA-F]+),\s*\{([^}]+)',
    re.S,
)
BODY_NAMES = ("kSnhHandleCmdReq", "kScriptEventExec", "kTickPlayerBbox", "kPlayerGetGameType")


def hits(data, needle):
    cursor = 0
    while True:
        cursor = data.find(needle, cursor)
        if cursor < 0:
            return
        yield cursor
        cursor += 1


def payload_hex(text):
    return bytes(int(x, 16) for x in re.findall(r"0x([\da-fA-F]+)", text))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("elf", type=Path)
    args = ap.parse_args()
    image = args.elf.read_bytes()
    digest = hashlib.sha256(image).hexdigest()
    if digest != SHA256:
        raise SystemExit("unexpected ELF sha256; refusing to label this image as 26.62: " + digest)
    text = SOURCE.read_text(encoding="utf-8")
    result = {"image_sha256": digest, "source": "M17-R2 uncommitted working-tree archive",
              "warning": "File-byte matches are candidates; not ABI, lifetime, authority or device validation.",
              "anchors": [], "body_checks": []}
    for name, label, rva_text, pattern in ANCHOR.findall(text):
        old = int(rva_text, 16)
        bs = payload_hex(pattern)
        found = sorted(hits(image, bs), key=lambda x: abs(x - old))
        result["anchors"].append({"name": name, "label": label, "m17_rva": hex(old),
                                  "signature": bs.hex(), "count": len(found),
                                  "nearest": [hex(x) for x in found[:5]]})
    for name in BODY_NAMES:
        pat = (r'constexpr uintptr_t ' + name + r'Rva = (0x[\da-fA-F]+);.*?'
               r'constexpr uintptr_t ' + name + r'SigOff = (0x[\da-fA-F]+);.*?'
               r'constexpr uint8_t ' + name + r'BodySig\[16\] = \{([^}]+)')
        match = re.search(pat, text, re.S)
        if not match:
            raise SystemExit("missing M17 body anchor " + name)
        old, off = int(match[1], 16), int(match[2], 16)
        bs = payload_hex(match[3])
        found = sorted((x - off for x in hits(image, bs)), key=lambda x: abs(x - old))
        result["body_checks"].append({"name": name, "m17_rva": hex(old), "offset": hex(off),
                                       "signature": bs.hex(), "count": len(found),
                                       "nearest": [hex(x) for x in found[:5]]})
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
