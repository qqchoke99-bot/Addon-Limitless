"""Synthetic RELA entries: regression for confusing relocation metadata with slots."""
import pathlib
import struct
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from engine import Image, R_AARCH64_RELATIVE, R_AARCH64_ABS64


class RelocationsTest(unittest.TestCase):
    def make_image(self):
        # Construct an image with an in-memory .rela.dyn, avoiding a copyrighted game file.
        image = Image.__new__(Image)
        data = bytearray(0x100)
        struct.pack_into('<QQq', data, 0x20, 0x80, R_AARCH64_RELATIVE, 0x1234)
        struct.pack_into('<QQq', data, 0x38, 0x88, (5 << 32) | R_AARCH64_ABS64, 9)
        struct.pack_into('<Q', data, 0x80, 0)
        struct.pack_into('<Q', data, 0x88, 0x999)
        image.data = data
        image._dynamic = {7: 0x20, 8: 48}
        image._relative = None
        image._unresolved = set()
        return image

    def test_relative_destination_gets_addend_not_raw_file_word(self):
        img = self.make_image()
        self.assertEqual(img.pointer(0x80), 0x1234)
        self.assertEqual(img.slots_referencing(0x1234), [0x80])
        self.assertEqual(img.pointer(0x20), 0x80)  # relocation metadata is not a slot

    def test_symbol_relocation_is_not_guessed_from_file_contents(self):
        img = self.make_image()
        with self.assertRaises(ValueError):
            img.pointer(0x88)

    def test_virtual_address_is_translated_before_raw_reads(self):
        img = self.make_image()
        # Raw file offset 0xa0 corresponds to VA 0x1080, not file offset 0x1080.
        img._loads = [(0, 0, 0x60), (0x1080, 0xa0, 0x20)]
        struct.pack_into('<Q', img.data, 0xa0, 0x12345678)
        self.assertEqual(img.pointer(0x1080), 0x12345678)
        self.assertEqual(img.read_vaddr(0x1080, 8), struct.pack('<Q', 0x12345678))
        with self.assertRaises(ValueError):
            img.pointer(0x10a0)  # not file-backed, e.g. BSS or a gap


if __name__ == '__main__':
    unittest.main()
