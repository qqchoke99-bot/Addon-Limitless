"""Relocation-aware reader for the Bedrock 1.26.62 AArch64 image.

The loader writes `base + addend` at every relocated offset, and for
`R_AARCH64_RELATIVE` the addend lives in `.rela.dyn`. The bytes sitting in the file at
that offset are frequently `0`, so any vtable analysis must go through the relocation
map instead of a raw scan. See docs/ENGINE-LAYOUT-26.62.md.

The image itself is not part of this repository (it is a game asset); pass a path.
"""
from __future__ import annotations

import struct

# Section layout of the shipped 342,231,392-byte AArch64 build.
TEXT = (0x6834C80, 0x6834C80 + 0xCD9ED48)
DATA_REL_RO = (0x13686FF0, 0x13686FF0 + 0x90A3D0)
DYNAMIC = (0x14660000, 0x240)

DT_RELA = 7
DT_RELASZ = 8
R_AARCH64_RELATIVE = 1027      # *offset = base + addend
# "Pointer already holds its value, add base to it" relocations. Android uses these for
# vtables and typeinfo links; they are as authoritative as RELATIVE and must be included,
# or a vtable's typeinfo word looks like it points nowhere.
R_AARCH64_ABS64 = 257


class Image:
    def __init__(self, path: str):
        with open(path, "rb") as handle:
            self.data = handle.read()
        self._relative: dict[int, int] | None = None
        self._dynamic: dict[int, int] | None = None

    @property
    def dynamic(self) -> dict[int, int]:
        if self._dynamic is None:
            table = {}
            offset, size = DYNAMIC
            for i in range(0, size, 16):
                tag, value = struct.unpack_from("<qQ", self.data, offset + i)
                if tag == 0:
                    break
                table[tag] = value
            self._dynamic = table
        return self._dynamic

    @property
    def rela(self) -> tuple[int, int]:
        """(file offset, size) of the .rela.dyn entries, from .dynamic."""
        return self.dynamic[DT_RELA], self.dynamic[DT_RELASZ]

    @property
    def relative(self) -> dict[int, int]:
        """offset -> value the loader places there, for every base-relative relocation.

        For RELATIVE the value comes from the addend; for ABS64 the pointer is already in
        the file. Both end up as `base + vaddr`, which is all the slot reader needs.
        """
        if self._relative is None:
            out: dict[int, int] = {}
            offset, size = self.rela
            for i in range(0, size, 24):
                r_offset, r_info, r_addend = struct.unpack_from("<QQq", self.data, offset + i)
                kind = r_info & 0xFFFFFFFF
                if kind == R_AARCH64_RELATIVE:
                    out[r_offset] = r_addend & 0xFFFFFFFFFFFFFFFF
                elif kind == R_AARCH64_ABS64:
                    out[r_offset] = struct.unpack_from("<Q", self.data, r_offset)[0]
            self._relative = out
        return self._relative

    def pointer(self, offset: int) -> int:
        """The value the loader places at `offset` (the addend when relocated)."""
        rel = self.relative
        if offset in rel:
            return rel[offset]
        return struct.unpack_from("<Q", self.data, offset)[0]

    def typeinfo_for(self, mangled_name: str) -> int | None:
        """Address of the typeinfo object for a mangled class name, if present.

        The object is `[vptr][&name]`; find the relocated word that points at the name
        string rather than assuming the layout, since the preceding bytes are not
        necessarily the vptr.
        """
        name = mangled_name.encode()
        name_addr = self.data.find(name + b"\0")
        if name_addr < 0:
            return None
        for off, value in self.relative.items():
            if value == name_addr and self.data[off - 8:off - 8 + 8] != b"":
                # typeinfo object begins 8 bytes before its name word.
                candidate = off - 8
                if candidate >= 0:
                    return candidate
        return None

    def slots_referencing(self, target: int, limit: int = 8) -> list[int]:
        """Offsets of relocated words whose value is `target`."""
        return [off for off, value in self.relative.items() if value == target][:limit]

    def is_text(self, value: int) -> bool:
        return TEXT[0] <= value < TEXT[1]
