# SPDX-License-Identifier: AGPL-3.0-only
import subprocess
import tempfile
import unittest
from pathlib import Path

from fakeprinter import BUSYBOX, REPO


class Scripts(unittest.TestCase):
    def test_syntax(self):
        printer = REPO / "printer"
        scripts = [*printer.rglob("*.sh"), printer / "opt-klipper/klipper-mode"]
        for script in scripts:
            done = subprocess.run([BUSYBOX, "ash", "-n", str(script)], capture_output=True, text=True)
            self.assertEqual(done.returncode, 0, f"{script}: {done.stderr}")

    def test_make_stick_refuses_private_key(self):
        with tempfile.TemporaryDirectory() as tmp:
            key = Path(tmp) / "id_ed25519"
            key.write_text("-----BEGIN OPENSSH PRIV" "ATE KEY-----\nfake\n")  # split: scanners
            done = subprocess.run(["bash", str(REPO / "tools/make_stick.sh"), "--key", str(key),
                                   "--out", f"{tmp}/out"], capture_output=True, text=True, timeout=30)
            self.assertNotEqual(done.returncode, 0)
            self.assertIn("PRIVATE", done.stderr)
            self.assertFalse((Path(tmp) / "out").exists())


if __name__ == "__main__":
    unittest.main()
