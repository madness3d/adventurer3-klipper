# SPDX-License-Identifier: AGPL-3.0-only
"""write.sh, run by BusyBox ash against a file in place of the device."""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

import fakeflash as fake
from fakeflash import image

BUSYBOX = shutil.which("busybox")
# BusyBox runs its own dd ahead of PATH, so faults are injected with a function
FAULTS = {
    "none": "",
    "damaged": 'dd() { command dd "$@"; case "$*" in *if=new_img*) printf X | '
               'command dd of="$BOOTLOGO_DEV" bs=1 seek=$DAMAGE_AT conv=notrunc 2>/dev/null ;; esac; }\n',
    "power cut": 'dd() { case "$*" in *if=new_head*) exit 9 ;; esac; command dd "$@"; }\n',
}


class WriteScript(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="ffa3-logo-")
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.old = fake.area()
        self.new = image.with_picture(self.old, fake.LOGO_AT, fake.OTHER)
        self.device = self.dir / "device"
        self.device.write_bytes(self.old)
        (self.dir / "proc/sys/vm").mkdir(parents=True)
        for name, data in image.write_parts(self.old, self.new, fake.LOGO_AT).items():
            (self.dir / name).write_bytes(data)
        shutil.copy(fake.REPO / "printer/boot-logo/write.sh", self.dir)

    def run_script(self, fault="none"):
        (self.dir / "prelude.sh").write_text(FAULTS[fault])
        env = dict(os.environ, BOOTLOGO_DEV=str(self.device), BOOTLOGO_PROC=str(self.dir / "proc"),
                   DAMAGE_AT=str(image.KERNEL_AT + fake.LOGO_AT + 5000))
        return subprocess.run(
            [BUSYBOX, "ash", "-c", f'. "{self.dir}/prelude.sh"; . "$0"', str(self.dir / "write.sh")],
            env=env, capture_output=True, text=True, timeout=30)

    def test_good_write(self):
        done = self.run_script()
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertIn("WRITE OK", done.stdout)
        self.assertEqual(self.device.read_bytes(), self.new)

    def test_unexpected_flash_is_not_written(self):
        changed = self.old[:-1] + b"\x01"
        self.device.write_bytes(changed)
        done = self.run_script()
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertIn("not as expected", done.stdout)
        self.assertEqual(self.device.read_bytes(), changed)

    def test_damaged_files_are_not_written(self):
        (self.dir / "new_img").write_bytes(b"junk")
        done = self.run_script()
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertEqual(self.device.read_bytes(), self.old)

    def test_damaged_write_is_undone(self):
        done = self.run_script("damaged")
        self.assertEqual(done.returncode, 2, done.stdout + done.stderr)
        self.assertIn("RESTORED", done.stdout)
        self.assertEqual(self.device.read_bytes(), self.old)

    def test_interrupted_before_the_header(self):
        done = self.run_script("power cut")
        self.assertEqual(done.returncode, 9, done.stdout + done.stderr)
        left = self.device.read_bytes()
        self.assertEqual(image.picture_of(left, fake.LOGO_AT), fake.OTHER)
        with self.assertRaisesRegex(image.Refused, "checksum of the kernel is wrong"):
            image.check_image(left)


if __name__ == "__main__":
    unittest.main()
