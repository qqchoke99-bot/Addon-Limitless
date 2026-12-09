import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from inspect_nbt_candidates import bl_target, inspect


class CandidateInspectionTest(unittest.TestCase):
    def test_bl_decodes_signed_aarch64_displacements(self):
        self.assertEqual(bl_target(0x94000003, 0x1000), 0x100c)
        self.assertEqual(bl_target(0x97ffffff, 0x1000), 0xffc)
        self.assertEqual(bl_target(0x96000000, 0x10000000), 0x8000000)

    def test_rejects_non_bl_and_wrong_image(self):
        for word in (0x14000000, 0xd63f0000, 0):
            with self.assertRaises(ValueError):
                bl_target(word, 0x1000)
        with self.assertRaises(ValueError):
            inspect(b'not a target image')


if __name__ == '__main__':
    unittest.main()
