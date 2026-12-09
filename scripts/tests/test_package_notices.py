"""Exercise notice packaging using dummy files, never an Android build."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[2]
PACKAGER = ROOT / "scripts/package_levipack.py"


class NoticePackagingTest(unittest.TestCase):
    def test_notices_and_manifest_for_mock_package(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            library = root / "libtest.so"
            library.write_bytes(b"not an Android library")
            manifest = root / "manifest.json"
            manifest.write_text('{"name":"test","overwrite_folders":["resources"]}')
            output = root / "mock.zip"
            run = subprocess.run([
                sys.executable, str(PACKAGER), "--library", str(library),
                "--manifest", str(manifest), "--mod-id", "test", "--output", str(output),
                "--license-file", str(ROOT / "LICENSE"),
                "--ui-notice-dir", str(ROOT / "resources/android/touch_buttons")
            ], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)
            with zipfile.ZipFile(output) as z:
                self.assertEqual(z.testzip(), None)
                self.assertEqual(z.read("test/licenses/LICENSE.txt"), (ROOT / "LICENSE").read_bytes())
                for name in ("NOTICE.md", "M17-NOTICE.txt"):
                    self.assertEqual(z.read("test/licenses/touch-ui/" + name),
                                     (ROOT / "resources/android/touch_buttons" / name).read_bytes())
                doc = json.loads(z.read("test/manifest.json"))
                self.assertIn("licenses", doc["overwrite_folders"])
                self.assertIn("resources", doc["overwrite_folders"])

    def test_missing_required_notice_fails_before_writing(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            library = root / "libtest.so"
            library.write_bytes(b"dummy")
            manifest = root / "manifest.json"
            manifest.write_text("{}")
            output = root / "mock.zip"
            run = subprocess.run([
                sys.executable, str(PACKAGER), "--library", str(library),
                "--manifest", str(manifest), "--mod-id", "test", "--output", str(output),
                "--ui-notice-dir", str(root / "missing")
            ], capture_output=True, text=True)
            self.assertNotEqual(run.returncode, 0)
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
