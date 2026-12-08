import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from inspect_client_vtable import candidates


class ImageFixture:
    def __init__(self):
        self.data = bytearray(0x1000)
        self.data[0x800:0x800 + 17] = b'14ClientInstance\0'
        self.words = {0x1f0: 0, 0x1f8: 0x700, 0x708: 0x800}
        self.words.update({0x200 + i * 8: 0x1100 + i * 4 for i in range(32)})
        self.words[0x200 + 24 * 8] = 0x1200
        self.relative = {0x200 + 24 * 8: 0x1200}

    def read_vaddr(self, address, size):
        return self.data[address:address + size]

    def pointer(self, address):
        if address not in self.words:
            raise ValueError('not a pointer')
        return self.words[address]

    def is_text(self, value):
        return 0x1000 <= value < 0x2000


class ProbeTest(unittest.TestCase):
    def test_primary_anchor(self):
        image = ImageFixture()
        self.assertEqual(candidates(image, 0x1200),
                         [(0x200, 0x700, image.words[0x2f0], image.words[0x2f8])])

    def test_wrong_type_and_non_code_rejected(self):
        image = ImageFixture()
        image.data[0x800] = ord('X')
        self.assertEqual(candidates(image, 0x1200), [])
        image.data[0x800] = ord('1')
        image.words[0x2f8] = 0x800
        self.assertEqual(candidates(image, 0x1200), [])

    def test_interior_hit_not_misread_as_primary_vtable(self):
        image = ImageFixture()
        image.words[0x1f0] = (1 << 64) - 16
        self.assertEqual(candidates(image, 0x1200), [])


if __name__ == '__main__':
    unittest.main()
