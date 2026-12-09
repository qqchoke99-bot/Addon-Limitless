"""Offline checks for the embedded UI artwork; no launcher or Android test."""
import importlib.util
from pathlib import Path
import struct
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("icons", ROOT / "scripts/gen_touch_button_icons.py")
icons = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(icons)


class TouchButtonIconsTest(unittest.TestCase):
    def test_generated_header_matches_sources(self):
        self.assertEqual(icons.OUTPUT.read_text(encoding="utf-8"), icons.generate())

    def test_png_chunks_crc_dimensions_and_compressed_data(self):
        for name in icons.NAMES:
            with self.subTest(name=name):
                data = (icons.ASSETS / (name + ".png")).read_bytes()
                self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
                offset, compressed, types = 8, bytearray(), []
                while offset < len(data):
                    size = struct.unpack_from(">I", data, offset)[0]
                    kind = data[offset + 4:offset + 8]
                    payload = data[offset + 8:offset + 8 + size]
                    self.assertEqual(len(payload), size)
                    crc = struct.unpack_from(">I", data, offset + 8 + size)[0]
                    self.assertEqual(zlib.crc32(kind + payload), crc)
                    types.append(kind)
                    if kind == b"IHDR":
                        self.assertEqual(struct.unpack_from(">II", payload), (512, 512))
                    if kind == b"IDAT":
                        compressed.extend(payload)
                    offset += size + 12
                    if kind == b"IEND":
                        break
                self.assertEqual(offset, len(data))
                self.assertEqual(types[0], b"IHDR")
                self.assertEqual(types[-1], b"IEND")
                self.assertTrue(zlib.decompress(compressed))


if __name__ == "__main__":
    unittest.main()
