"""Synthetic checks for catalog boundaries and partial unresolved vtables."""
import pathlib
import struct
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import catalog_engine_262 as catalog


class FakeImage:
    def __init__(self):
        self.data = bytes(0x400)
        self.relative = {0x108: 0x20, 0x188: 0x100}
        self.words = {0x180: 0, 0x190: 0x300, 0x198: 0x304}

    def pointer(self, address):
        if address == 0x1a0:
            raise ValueError('symbol-dependent relocation')
        return self.words[address]

    def is_text(self, address):
        return 0x300 <= address < 0x400

    def read_vaddr(self, address, size):
        return self.data[address:address + size]


class CatalogTest(unittest.TestCase):
    def test_unresolved_later_slot_keeps_observed_prefix(self):
        image = FakeImage()
        with mock.patch.object(catalog, 'find_class_names', return_value={0x20: ['Example']}), \
             mock.patch.object(catalog, 'RELRO', (0x100, 0x200)):
            names, tables = catalog.find_tables(image)
        self.assertEqual(names['Example'], [0x100])
        self.assertEqual(tables['Example'], [(0x100, 0x190, [0x300, 0x304])])

    def test_eh_data_relative_signed_encoding_and_truncation(self):
        image = FakeImage()
        data = bytearray(image.data)
        data[0x80:0x84] = bytes((1, 0x1b, 0x03, 0x3b))
        struct.pack_into('<I', data, 0x88, 2)
        struct.pack_into('<ii', data, 0x8c, 0x100, 1)
        struct.pack_into('<ii', data, 0x94, -0x10, 2)
        image.data = bytes(data)
        with mock.patch.object(catalog, 'EH_HDR', (0x80, 28)):
            self.assertEqual(catalog.frame_entries(image), (2, {0x180, 0x70}))
        with mock.patch.object(catalog, 'EH_HDR', (0x80, 20)):
            with self.assertRaises(ValueError):
                catalog.frame_entries(image)

    def test_reject_wrong_eh_encoding(self):
        with mock.patch.object(catalog, 'EH_HDR', (0x80, 12)):
            with self.assertRaises(ValueError):
                catalog.frame_entries(FakeImage())

    def test_pattern_counter_across_chunk_boundary(self):
        try:
            import ahocorasick  # noqa: F401
        except ImportError:
            self.skipTest('optional pyahocorasick dependency not installed')
        chunk = 4 * 1024 * 1024
        pattern = bytes(range(24))
        data = bytearray(b'\xff' * (chunk + 64))
        data[10:34] = pattern
        data[chunk - 12:chunk + 12] = pattern
        image = FakeImage()
        image.data = bytes(data)
        with mock.patch.object(catalog, 'TEXT', (0, len(data))):
            counts = catalog.count_patterns(image, {pattern})
        self.assertEqual(counts[pattern], 2)


if __name__ == '__main__':
    unittest.main()
