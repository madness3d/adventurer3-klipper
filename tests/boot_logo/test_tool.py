# SPDX-License-Identifier: AGPL-3.0-only
"""The whole tool against a fake printer behind a stub ssh."""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import fakeflash as fake
from fakeflash import image

TOOL = fake.REPO / "tools/boot_logo.py"
STUB = Path(__file__).with_name("fake_ssh.py")


class Tool(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="ffa3-logo-")
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.printer = self.dir / "printer"
        for sub in ("tmp", "proc/sys/vm", "sys/block/mmcblk0/mmcblk0p1"):
            (self.printer / sub).mkdir(parents=True)
        self.partition_at(40960)
        self.device = self.printer / "device"
        self.old = self.on_flash = fake.area()
        self.device.write_bytes(self.old)
        self.picture = self.dir / "mine.img"
        self.picture.write_bytes(fake.OTHER)
        ssh = self.dir / "bin/ssh"
        ssh.parent.mkdir()
        ssh.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{STUB}" "$@"\n')
        ssh.chmod(0o755)
        self.env = dict(os.environ, FAKE_PRINTER=str(self.printer), BUSYBOX=shutil.which("busybox"),
                        HOME=str(self.dir), PATH=f"{ssh.parent}:{os.environ['PATH']}")
        self.assertEqual(shutil.which("ssh", path=self.env["PATH"]), str(ssh))

    def partition_at(self, sector):
        (self.printer / "sys/block/mmcblk0/mmcblk0p1/start").write_text(f"{sector}\n")

    def tool(self, *args, answer="", **env):
        return subprocess.run([sys.executable, "-B", str(TOOL), "--printer", "printer.invalid", *args],
                              env=dict(self.env, **env), input=answer, capture_output=True,
                              text=True, timeout=60)

    def commands(self):
        path = self.printer / "commands"
        return path.read_text() if path.exists() else ""

    def backups(self):
        return sorted((self.dir / "adventurer3-backup").glob("*.bin"))

    def assert_untouched(self, done, code=3):
        self.assertEqual(done.returncode, code, done.stdout + done.stderr)
        self.assertIn("Nothing was changed.", done.stdout)
        self.assertNotIn("write.sh", self.commands())
        self.assertEqual(self.device.read_bytes(), self.on_flash)

    def test_write_and_restore(self):
        done = self.tool("--picture", str(self.picture), answer="yes\n")
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertIn("Restart the printer to see it.", done.stdout)
        self.assertEqual(self.device.read_bytes(), image.with_picture(self.old, fake.LOGO_AT, fake.OTHER))
        [backup] = self.backups()
        self.assertEqual(backup.read_bytes(), self.old)
        self.assertEqual(backup.stat().st_mode & 0o777, 0o600)
        self.assertEqual(backup.parent.stat().st_mode & 0o777, 0o700)
        self.assertEqual(list((self.printer / "tmp").iterdir()), [])
        done = self.tool("--restore", str(backup), "--yes")
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertEqual(self.device.read_bytes(), self.old)
        self.assertEqual(len(self.backups()), 2)

    def test_default_picture(self):
        self.assertEqual(self.tool("--yes").returncode, 0)
        shipped = (fake.REPO / "printer/boot-logo/a3.img").read_bytes()
        self.assertEqual(image.picture_of(self.device.read_bytes(), fake.LOGO_AT), shipped)

    def test_check(self):
        done = self.tool("--check")
        self.assertIn("can be replaced", done.stdout)
        self.assert_untouched(done, code=0)
        self.assertEqual(self.backups(), [])

    def test_not_confirmed(self):
        self.assert_untouched(self.tool("--picture", str(self.picture), answer="y\n"), code=1)
        self.assert_untouched(self.tool("--picture", str(self.picture)), code=1)

    def test_same_picture(self):
        self.picture.write_bytes(fake.PICTURE)
        done = self.tool("--picture", str(self.picture), "--yes")
        self.assertEqual(done.returncode, 0, done.stdout)
        self.assertIn("Nothing to do", done.stdout)
        self.assertNotIn("write.sh", self.commands())
        self.assertEqual(self.backups(), [])

    def test_partition_too_early(self):
        self.partition_at(2048)
        done = self.tool("--yes")
        self.assertIn("sector 2048", done.stdout)
        self.assert_untouched(done)

    def test_bad_flash(self):
        cases = ((fake.area(fake.kernel(copies=0)), "not found"),
                 (fake.area(fake.kernel(copies=2)), "2 times"),
                 (fake.area(fake.kernel(address=fake.LOAD + 0x900000)), "outside"),
                 (fake.area(magic=1), "magic"),
                 (self.old[:image.KERNEL_AT] + b"\0" + self.old[image.KERNEL_AT + 1:], "checksum of the kernel"))
        for self.on_flash, message in cases:
            self.device.write_bytes(self.on_flash)
            done = self.tool("--yes")
            self.assertIn(message, done.stdout)
            self.assert_untouched(done)

    def test_no_spare_is_warned(self):
        self.on_flash = fake.area(spare=False)
        self.device.write_bytes(self.on_flash)
        done = self.tool("--check")
        self.assertIn("no spare kernel found", done.stdout)

    def test_restore_refuses_another_kernel(self):
        backup = self.dir / "other.bin"
        backup.write_bytes(fake.area(fake.kernel(filler=b"\x77")))
        done = self.tool("--restore", str(backup), "--yes")
        self.assertIn("another kernel", done.stdout)
        self.assert_untouched(done)

    def test_bad_picture_does_not_reach_the_printer(self):
        for name, data in (("short.img", b"x"), ("a.bmp", b"x"), ("broken.png", b"x")):
            (self.dir / name).write_bytes(data)
            self.assert_untouched(self.tool("--picture", str(self.dir / name), "--yes"))
        self.assert_untouched(self.tool("--picture", str(self.dir / "none.img"), "--yes"))
        self.assertEqual(self.commands(), "")

    def test_lost_connection(self):
        done = self.tool("--picture", str(self.picture), "--yes", FAKE_DROP="1")
        self.assertEqual(done.returncode, 4, done.stdout)
        self.assertIn("connection was lost", done.stdout)


if __name__ == "__main__":
    unittest.main()
