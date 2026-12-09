import pathlib
import struct
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from inspect_item_flow import inspect, plt_import, plt_slot


def fake_elf(reloc_type=1026, symbol_index=1):
    data = bytearray(0x800)
    data[:6] = b'\x7fELF\x02\x01'
    struct.pack_into('<Q', data, 0x28, 0x400)
    struct.pack_into('<HHH', data, 0x3a, 64, 5, 1)
    names = b'\0.shstrtab\0.dynstr\0.dynsym\0.rela.plt\0'
    strings = b'\0string_assignment\0'
    data[0x80:0x80 + len(names)] = names
    data[0xc0:0xc0 + len(strings)] = strings
    struct.pack_into('<IBBHQQ', data, 0x118, 1, 0, 0, 0, 0, 0)
    struct.pack_into('<QQq', data, 0x180, 0x1234, (symbol_index << 32) | reloc_type, 0)

    def section(i, name, typ, offset, size, link=0, entsize=0):
        struct.pack_into('<IIQQQQIIQQ', data, 0x400 + i * 64,
                         names.find(name), typ, 0, 0, offset, size, link, 0, 1, entsize)
    section(1, b'.shstrtab', 3, 0x80, len(names))
    section(2, b'.dynstr', 3, 0xc0, len(strings))
    section(3, b'.dynsym', 11, 0x100, 48, 2, 24)
    section(4, b'.rela.plt', 4, 0x180, 24, 3, 24)
    return bytes(data)


class ItemFlowTests(unittest.TestCase):
    def test_plt_decodes_and_rejects_altered_instructions(self):
        entry = bytes.fromhex('d04e00b011f640f910a2079120021fd6')
        self.assertEqual(plt_slot(entry, 0), 0x9d91e8)
        # ADRP displacement is signed, even when the target page is before PC.
        backward = struct.pack('<I', 0xf0fffff0) + entry[4:]
        self.assertEqual(plt_slot(backward, 0), -0x1000 + 0x1e8)
        for index in (0, 4, 8, 12):
            altered = bytearray(entry)
            altered[index:index + 4] = b'\0\0\0\0'
            with self.assertRaises(ValueError):
                plt_slot(altered, 0)

    def test_finds_relocation_symbol_and_rejects_missing_or_malformed(self):
        self.assertEqual(plt_import(fake_elf(), 0x1234), 'string_assignment')
        with self.assertRaises(ValueError):
            plt_import(fake_elf(), 0x9999)
        with self.assertRaises(ValueError):
            plt_import(fake_elf(reloc_type=1027), 0x1234)
        with self.assertRaises(ValueError):
            plt_import(fake_elf(symbol_index=20), 0x1234)
        with self.assertRaises(ValueError):
            plt_import(b'not elf', 0x1234)

    def test_refuses_unrecognized_image(self):
        class FakeImage:
            data = b'not the target'
        with self.assertRaises(ValueError):
            inspect(FakeImage())


if __name__ == '__main__':
    unittest.main()
