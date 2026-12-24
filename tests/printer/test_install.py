# SPDX-License-Identifier: AGPL-3.0-only
import unittest

from fakeprinter import FAKE_AUTO_RUN, FAKE_AUTO_RUN_A3, FAKE_DNSMASQ, KEY, FakePrinter


class Install(unittest.TestCase):
    def setUp(self):
        self.p = FakePrinter()
        self.addCleanup(self.p.close)

    def read(self, path):
        return (self.p.root / path).read_text()

    def assert_refused(self, message, **install):
        before = self.p.snapshot()
        done, result = self.p.install(**install)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertTrue(result.startswith("FAILED: "), result)
        self.assertIn(message, result)
        self.assertEqual(self.p.snapshot(), before)
        self.assertEqual(self.read("dev/fb0"), "screen stopped\n")

    def test_fresh_install(self):
        self.p.make_stick(keys="# comment\r\n" + KEY + "\r\n")
        (self.p.root / "root/.ssh").mkdir()
        (self.p.root / "root/.ssh/authorized_keys").write_text("ssh-rsa AAAAold old")
        done, result = self.p.install()
        self.assertEqual(result, "OK", done.stderr + (self.p.stick / "ffa3_result/log.txt").read_text())
        self.assertEqual(self.read("dev/fb0"), "screen done\n")
        self.assertEqual(self.read("root/.ssh/authorized_keys"), f"ssh-rsa AAAAold old\n{KEY}\n")
        self.assertEqual(self.read("etc/dnsmasq.conf"), FAKE_DNSMASQ + "no-dhcp-interface=br-lan\n")
        self.assertEqual(self.read("etc/dnsmasq.conf.stock"), FAKE_DNSMASQ)
        self.assertEqual(self.read("opt/auto_run.sh.stock"), FAKE_AUTO_RUN)
        lines = self.read("opt/auto_run.sh").splitlines(keepends=True)
        at = next(i for i, line in enumerate(lines) if line.startswith("# Klipper mode"))
        self.assertIn("finder-rush-mips -1 -qws", lines[at + 6])
        self.assertIn("\texit 0\n", lines[at:at + 6])
        self.assertEqual("".join(lines[:at] + lines[at + 6:]), FAKE_AUTO_RUN)
        for name in ("klipper-mode", "mcu.sh", "start.sh", "bridge.sh", "ffui"):
            self.assertEqual((self.p.root / "opt/klipper" / name).stat().st_mode & 0o777, 0o755)
        self.assertFalse((self.p.root / "opt/klipper/enabled").exists())
        for kind in ("ed25519", "ecdsa", "rsa"):
            self.assertTrue((self.p.root / f"etc/ssh/ssh_host_{kind}_key").exists())
        backup = self.p.stick / "ffa3_result/backup"
        self.assertTrue((backup / "COMPLETE").exists())
        self.assertEqual((backup / "mtd3.bin").read_text(), "content of mtd3\n")
        self.assertIn("mmcblk0p1.img", (backup / "backup.md5").read_text())
        self.assertNotIn("AAAA", (self.p.stick / "ffa3_result/log.txt").read_text())

    def test_second_run_changes_nothing(self):
        self.p.make_stick()
        self.assertEqual(self.p.install()[1], "OK")
        (self.p.root / "opt/klipper/enabled").write_text("")
        image = self.p.stick / "ffa3_result/backup/mmcblk0p1.img"
        original = image.read_bytes()
        (self.p.root / "dev/mmcblk0p1").write_text("changed since")
        before = self.p.snapshot()
        self.p.set(free="10")
        self.assertEqual(self.p.install()[1], "OK")
        self.assertEqual(self.p.snapshot(), before)
        self.assertEqual(image.read_bytes(), original)

    def log(self):
        return (self.p.stick / "ffa3_result/log.txt").read_text()

    def assert_lines_before(self, start, original):
        lines = self.read("opt/auto_run.sh").splitlines(keepends=True)
        at = next(i for i, line in enumerate(lines) if line.startswith("# Klipper mode"))
        self.assertTrue(lines[at + 6].startswith(start), lines)
        self.assertEqual("".join(lines[:at] + lines[at + 6:]), original)

    def test_tested_combination_is_plain_ok(self):
        self.p.make_stick()
        self.assertEqual(self.p.install()[1], "OK")
        self.assertNotIn("not tested", self.log())

    def test_adventurer3(self):
        self.p.make_stick()
        (self.p.root / "opt/auto_run.sh").write_text(FAKE_AUTO_RUN_A3)
        self.assertEqual(self.p.install(machine="Adventurer3")[1], "OK (not tested: Adventurer3)")
        self.assert_lines_before("/opt/PROGRAM/ffstartup-mipsle", FAKE_AUTO_RUN_A3)
        self.assertIn("model Adventurer3, auto_run.sh md5 ", self.log())
        self.assertIn(": not tested, continuing", self.log())
        self.assertEqual(self.read("dev/fb0"), "screen done\n")
        self.assertEqual(self.p.klipper_mode("uninstall").returncode, 0)
        self.assertEqual((self.p.root / "opt/auto_run.sh").read_bytes(), FAKE_AUTO_RUN_A3.encode())

    def test_unknown_boot_script_continues(self):
        self.p.make_stick()
        other = FAKE_AUTO_RUN + "# other version\n"
        (self.p.root / "opt/auto_run.sh").write_text(other)
        self.assertEqual(self.p.install()[1], "OK (not tested: Adventurer3-Lite)")
        self.assertIn("not tested, continuing", self.log())
        self.assert_lines_before("/opt/finder_rush/", other)
        # a second run judges the kept original, not the patched file
        self.assertEqual(self.p.install()[1], "OK (not tested: Adventurer3-Lite)")

    def assert_no_place(self, script):
        self.p.make_stick()
        (self.p.root / "opt/auto_run.sh").write_text(script)
        self.assert_refused("open an issue and attach log.txt")
        self.assertIn("\n".join(script.splitlines()[-15:]), self.log())
        self.assertFalse((self.p.stick / "ffa3_result/backup/COMPLETE").exists())
        self.assertNotIn("opkg install", self.p.events())

    def test_no_start_line(self):
        self.assert_no_place("#!/bin/sh\n" + "".join(f"echo {i}\n" for i in range(30)))

    def test_two_start_lines(self):
        self.assert_no_place(FAKE_AUTO_RUN + FAKE_AUTO_RUN_A3.splitlines()[-1] + "\n")

    def test_damaged_file(self):
        self.p.make_stick()
        (self.p.stick / "ffa3/opt-klipper/start.sh").write_text("broken")
        self.assert_refused("damaged")

    def test_no_key(self):
        self.p.make_stick(keys="# Put your key here: ssh-ed25519 AAAA...\n")
        self.assert_refused("authorized_keys")

    def test_patched_boot_script_without_original(self):
        self.p.make_stick()
        (self.p.root / "opt/auto_run.sh").write_text("#!/bin/sh\n# /opt/klipper/enabled\n")
        self.assert_refused("auto_run.sh")

    def test_ui_missing(self):
        self.p.make_stick()
        (self.p.stick / "ffa3/opt-klipper/ffui").unlink()
        manifest = self.p.stick / "ffa3/MANIFEST.md5"
        manifest.write_text("".join(l for l in manifest.read_text().splitlines(True) if "ffui" not in l))
        self.assert_refused("ffui")

    def test_stick_too_full(self):
        self.p.make_stick()
        self.p.set(free="699999")
        self.assert_refused("KiB free")

    def test_missing_package_leaves_boot_script(self):
        self.p.make_stick()
        self.p.set(opkg_drops="socat")
        self.assertIn("socat", self.p.install()[1])
        self.assertEqual(self.read("opt/auto_run.sh"), FAKE_AUTO_RUN)
        self.assertEqual(self.read("etc/dnsmasq.conf"), FAKE_DNSMASQ)


if __name__ == "__main__":
    unittest.main()
