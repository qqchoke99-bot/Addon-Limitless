"""Relocation-aware reader for the Bedrock 1.26.62 AArch64 image.

For `R_AARCH64_RELATIVE`, the loader writes `base + addend` at the destination;
the addend lives in `.rela.dyn`. The bytes sitting in the file at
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
# ABS64 is symbol-dependent (S + A), not generally base + file contents.
# It is deliberately not resolved without a dynamic-symbol lookup.
R_AARCH64_ABS64 = 257


class Image:
    def __init__(self, path: str):
        with open(path, "rb") as handle:
            self.data = handle.read()
        self._relative: dict[int, int] | None = None
        self._unresolved: set[int] = set()
        self._dynamic: dict[int, int] | None = None
        self._loads = self._parse_loads()

    def _parse_loads(self):
        """File-backed PT_LOAD mappings, as (vaddr, file_offset, filesz)."""
        data = self.data
        if len(data) < 64 or data[:6] != b'\x7fELF\x02\x01':
            raise ValueError('expected little-endian ELF64')
        phoff = struct.unpack_from('<Q', data, 0x20)[0]
        entsize, count = struct.unpack_from('<HH', data, 0x36)
        if entsize < 56 or phoff + entsize * count > len(data):
            raise ValueError('invalid ELF program headers')
        loads = []
        for i in range(count):
            typ, _flags, off, va, _pa, filesz, _memsz, _align = struct.unpack_from(
                '<IIQQQQQQ', data, phoff + i * entsize)
            if typ == 1:
                if off > len(data) or filesz > len(data) - off:
                    raise ValueError('PT_LOAD exceeds file')
                loads.append((va, off, filesz))
        if not loads:
            raise ValueError('no PT_LOAD segments')
        return loads

    def file_offset(self, va: int, size: int = 1) -> int:
        """Map a virtual address to file bytes; reject unbacked BSS and gaps."""
        if va < 0 or size < 0:
            raise ValueError('negative address or size')
        # Synthetic fixtures use a single identity mapping unless specified.
        loads = getattr(self, '_loads', [(0, 0, len(self.data))])
        for start, offset, length in loads:
            if va >= start and va - start <= length and size <= length - (va - start):
                return offset + va - start
        raise ValueError(f'virtual address {va:#x} is not file-backed')

    def read_vaddr(self, va: int, size: int) -> bytes:
        offset = self.file_offset(va, size)
        return self.data[offset:offset + size]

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
        """Map R_AARCH64_RELATIVE destinations to their RVA addends.

        This is not a complete dynamic linker: symbol-based relocations are excluded.
        """
        if self._relative is None:
            out: dict[int, int] = {}
            address, size = self.rela
            offset = self.file_offset(address, size)
            for i in range(0, size, 24):
                r_offset, r_info, r_addend = struct.unpack_from("<QQq", self.data, offset + i)
                if r_info == R_AARCH64_RELATIVE:
                    out[r_offset] = r_addend & 0xFFFFFFFFFFFFFFFF
                else:
                    # Symbol and other dynamic relocations require more loader state.
                    self._unresolved.add(r_offset)
            self._relative = out
        return self._relative

    def pointer(self, offset: int) -> int:
        """The value the loader places at `offset` (the addend when relocated)."""
        rel = self.relative
        if offset in rel:
            return rel[offset]
        if offset in self._unresolved:
            raise ValueError(f"cannot resolve symbol-dependent relocation at {offset:#x}")
        return struct.unpack_from("<Q", self.data, self.file_offset(offset, 8))[0]

    def typeinfo_for(self, mangled_name: str) -> int | None:
        """Candidate typeinfo address for a mangled class name, if present.

        The object is `[vptr][&name]`; find the relocated word that points at the name
        string rather than assuming the layout, since the preceding bytes are not
        necessarily the vptr.
        """
        name = mangled_name.encode()
        name_addr = self.data.find(name + b"\0")
        if name_addr < 0:
            return None
        for off, value in self.relative.items():
            if value == name_addr and off >= 8:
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
