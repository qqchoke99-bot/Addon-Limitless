import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
from scan_upstream_signatures import find_matches


class SignatureScanTests(unittest.TestCase):
    def test_wildcards_and_overlaps(self):
        data = bytes.fromhex('ff aa 01 aa 01 aa ff')
        self.assertEqual(find_matches(data, 'aa ? aa', 0, len(data)), [1, 3])
        self.assertEqual(find_matches(data, '? aa 01', 0, len(data)), [0, 2])

    def test_scan_boundaries_and_missing_fixed_bytes(self):
        data = bytes.fromhex('aa bb cc aa bb')
        self.assertEqual(find_matches(data, 'aa bb cc', 1, len(data)), [])
        self.assertEqual(find_matches(data, 'aa bb cc', 0, 2), [])
        with self.assertRaises(ValueError):
            find_matches(data, '? ??', 0, len(data))


if __name__ == '__main__':
    unittest.main()
