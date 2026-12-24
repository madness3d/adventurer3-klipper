# SPDX-License-Identifier: AGPL-3.0-only
import unittest

from fakeprinter import FAKE_AUTO_RUN, FAKE_AUTO_RUN_A3, FAKE_DNSMASQ, REPO, FakePrinter

FIRMWARE = b"K" * 20000


class Installed(unittest.TestCase):
    def setUp(self):
        self.p = FakePrinter()
        self.addCleanup(self.p.close)
        self.p.make_stick()
        self.assertEqual(self.p.install()[1], "OK")
        (self.p.state / "events").unlink()
        self.k = self.p.root / "opt/klipper"
        (self.k / "klipper.bin").write_bytes(FIRMWARE)
        self.p.set(proc_socat="", **{"proc_finder-rush-mips": ""})

    def writes(self):
        return [e for e in self.p.events() if e.startswith("stm32flash -w")]

    def test_on(self):
        done = self.p.klipper_mode("on")
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertIn("Klipper mode is on. The printer restarts now.", done.stdout)
        self.assertNotIn("RESULT", done.stdout)
        self.assertTrue((self.k / "enabled").exists())
        events = self.p.events()
        self.assertIn("reboot", events)
        self.assertEqual(len(self.writes()), 1)
        self.assertIn(" -v ", self.writes()[0])
        first_flash = next(i for i, e in enumerate(events) if e.startswith("stm32flash"))
        for kill in ("kill 101", "kill 102", "killall socat", "killall finder-rush-mips"):
            self.assertLess(events.index(kill), first_flash)
        self.assertNotIn("kill 103", events)
        self.assertNotIn("kill 104", events)
        # BOOT0 is low again and the chip powered at the end
        self.assertEqual((self.p.root / "sys/class/gpio/gpio39/value").read_text(), "0\n")
        self.assertEqual((self.p.root / "sys/class/gpio/gpio19/value").read_text(), "1\n")
        # the loader is entered with BOOT0 high
        self.assertIn("gpio 1 1 ", events)

    def test_gpio41_untouched(self):
        self.p.klipper_mode("on")
        self.assertEqual((self.p.root / "sys/class/gpio/gpio41/value").read_text(), "sentinel")
        self.assertEqual(sorted(x.name for x in (self.p.root / "sys/class/gpio/gpio41").iterdir()), ["value"])
        self.assertNotIn("41", (self.p.root / "sys/class/gpio/export").read_text())
        for script in (REPO / "printer").rglob("*"):
            if script.is_file() and script.suffix not in (".img", ".png"):
                code = [l.split("#")[0] for l in script.read_text().splitlines()]
                self.assertFalse(any("gp 41" in l or "gpio41" in l for l in code), script)

    def test_stubborn_process_is_killed_hard(self):
        self.p.set(stubborn_socat="")
        self.assertEqual(self.p.klipper_mode("on").returncode, 0)
        self.assertIn("killall -9 socat", self.p.events())

    def test_on_with_other_file_keeps_a_copy(self):
        other = self.p.root / "tmp/new.bin"
        other.write_bytes(b"N" * 30000)
        self.assertEqual(self.p.klipper_mode("firmware", str(other)).returncode, 0)
        self.assertEqual((self.k / "klipper.bin").read_bytes(), b"N" * 30000)

    def assert_nothing_done(self, message, *args):
        before = self.p.snapshot()
        done = self.p.klipper_mode(*(args or ("on",)))
        self.assertEqual(done.returncode, 3, done.stdout + done.stderr)
        self.assertIn(message, done.stdout)
        self.assertEqual(self.p.snapshot(), before)
        self.assertEqual(self.p.events(), [])

    def test_bad_files(self):
        tmp = self.p.root / "tmp"
        (tmp / "a.hex").write_bytes(FIRMWARE)
        (tmp / "small.bin").write_bytes(b"x" * 9999)
        (tmp / "big.bin").write_bytes(b"x" * 262145)
        self.assert_nothing_done("not found", "on", str(tmp / "none.bin"))
        self.assert_nothing_done(".bin", "on", str(tmp / "a.hex"))
        self.assert_nothing_done("9999 bytes", "on", str(tmp / "small.bin"))
        self.assert_nothing_done("262145 bytes", "firmware", str(tmp / "big.bin"))

    def test_board_warnings_do_not_stop(self):
        for marker in ("N32", "HK32"):
            (self.p.root / "root" / marker).write_text("")
        for f in (self.p.root / "opt/stm32").iterdir():
            f.unlink()
        done = self.p.klipper_mode("on")
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertIn("/root/HK32 found", done.stdout)
        self.assertIn("Nation N32 chips have not worked", done.stdout)
        self.assertIn("warning: no stock motion firmware found on the printer", done.stdout)
        self.assertNotIn("has not been tested", done.stdout)
        done = self.p.klipper_mode("off")
        self.assertIn("update package", done.stdout)
        self.assertNotIn("press OK", done.stdout)

    def use_adventurer3(self):
        f = self.p.root / "opt/auto_run.sh"
        f.write_text(f.read_text().replace("MACHINE=Adventurer3-Lite", "MACHINE=Adventurer3"))

    def test_untested_model_is_warned_and_continues(self):
        self.use_adventurer3()
        self.assertEqual(self.p.klipper_mode("status").stdout.splitlines()[0],
                         "model: Adventurer3 (not tested)")
        for args in (("on",), ("firmware", str(self.k / "klipper.bin"))):
            done = self.p.klipper_mode(*args)
            self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
            self.assertEqual(done.stdout.splitlines()[0], "Model Adventurer3 has not been tested.")
            self.assertIn("TMC2209", done.stdout)
            self.assertIn("power switch", done.stdout)

    def test_not_installed_boot_script(self):
        (self.p.root / "opt/auto_run.sh").write_text(FAKE_AUTO_RUN)
        self.assert_nothing_done("auto_run.sh")

    def test_dhcp_line_missing(self):
        (self.p.root / "etc/dnsmasq.conf").write_text(FAKE_DNSMASQ)
        self.assert_nothing_done("no-dhcp-interface")

    def assert_not_written(self, message, *args):
        done = self.p.klipper_mode(*args)
        self.assertEqual(done.returncode, 3, done.stdout + done.stderr)
        self.assertIn(message, done.stdout)
        self.assertEqual(self.writes(), [])
        self.assertFalse((self.k / "enabled").exists())
        self.assertNotIn("reboot", self.p.events())

    def test_other_chip_needs_any_chip(self):
        self.p.set(chip="0x0410")
        self.assert_not_written("chip: 0x0410 - not tested, nothing was changed", "on")
        self.assert_not_written("--any-chip", "firmware", str(self.k / "klipper.bin"))
        done = self.p.klipper_mode("on", "--any-chip")
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertIn("writing anyway", done.stdout)
        done = self.p.klipper_mode("firmware", str(self.k / "klipper.bin"), "--any-chip")
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertEqual(len(self.writes()), 2)

    def test_no_answer_is_always_refused(self):
        self.p.set(chip="none")
        for args in (("on",), ("on", "--any-chip")):
            self.assert_not_written("chip: no answer - nothing can be written", *args)

    def test_chip_unknown_to_stm32flash(self):
        self.p.set(chip="unknown:0x440")
        self.assert_not_written("chip: 0x440 - stm32flash cannot write this chip", "on", "--any-chip")

    def test_check(self):
        for chip, code, line in (("0x0414", 0, "chip: 0x0414 - tested"),
                                 ("0x0410", 3, "chip: 0x0410 - not tested (see --any-chip)"),
                                 ("unknown:0x440", 3, "chip: 0x440 - not tested (stm32flash cannot write this chip)"),
                                 ("none", 3, "chip: no answer")):
            self.p.set(chip=chip)
            done = self.p.klipper_mode("check")
            self.assertEqual(done.returncode, code, done.stderr)
            self.assertEqual(done.stdout.splitlines(), [line, "Restart the printer to get the screen back."])
        self.assertEqual(self.writes(), [])
        self.assertNotIn("reboot", self.p.events())

    def test_stock_programs_are_stopped(self):
        self.p.process(301, "/opt/PROGRAM/ffstartup-mipsle")
        self.p.process(302, "/opt/finder_rush/exe/other", fd="/dev/ttyS1")
        self.p.process(303, "/opt/PROGRAM/control", fd="/dev/ttyS1")
        self.p.process(304, "/usr/sbin/sshd", fd="/dev/null")
        self.p.set(stubborn_303="")
        done = self.p.klipper_mode("on")
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        events = self.p.events()
        for kill in ("kill 301", "kill 302", "kill 303", "kill -9 303"):
            self.assertIn(kill, events)
        self.assertFalse(any("304" in e for e in events))

    def test_unknown_holder_of_the_port(self):
        self.p.process(400, "/usr/bin/something", fd="/dev/ttyS1")
        self.assert_not_written("still holds /dev/ttyS1", "on")
        self.assertFalse(any(e.startswith("stm32flash") or "400" in e for e in self.p.events()))

    def test_second_write_succeeds(self):
        self.p.set(fail_writes="1")
        self.assertEqual(self.p.klipper_mode("on").returncode, 0)
        self.assertEqual(len(self.writes()), 2)
        self.assertTrue((self.k / "enabled").exists())

    def test_both_writes_fail(self):
        (self.k / "enabled").write_text("")
        self.p.set(fail_writes="2")
        done = self.p.klipper_mode("firmware", str(self.k / "klipper.bin"))
        self.assertEqual(done.returncode, 4, done.stdout + done.stderr)
        self.assertIn("press ok to repair", done.stdout)
        self.assertFalse((self.k / "enabled").exists())
        self.assertNotIn("reboot", self.p.events())
        self.assertEqual((self.p.root / "sys/class/gpio/gpio39/value").read_text(), "0\n")

    def test_one_job_at_a_time(self):
        (self.p.root / "tmp/klipper-mode.lock").mkdir()
        self.assert_nothing_done("Another klipper-mode job", "on")
        self.assert_nothing_done("still running", "off")

    def test_status(self):
        done = self.p.klipper_mode("status")
        self.assertEqual(done.stdout.splitlines(), [
            "model: Adventurer3-Lite", "mode: stock", "firmware: /opt/klipper/klipper.bin (20000 bytes)", "bridge: running"])
        (self.k / "klipper.bin").unlink()
        (self.k / "enabled").write_text("")
        (self.p.state / "proc_socat").unlink()
        self.assertEqual(self.p.klipper_mode("status").stdout.splitlines(),
                         ["model: Adventurer3-Lite", "mode: klipper", "firmware: missing", "bridge: not running"])
        self.assertEqual(self.p.events(), [])

    def test_usage(self):
        for args in ((), ("nonsense",), ("firmware",), ("firmware", "--any-chip"), ("on", "a.bin", "b.bin")):
            done = self.p.klipper_mode(*args)
            self.assertEqual(done.returncode, 2)
            self.assertIn("Usage:", done.stdout)

    def test_off(self):
        self.assertEqual(self.p.klipper_mode("off").returncode, 0)
        self.assertEqual(self.p.events(), [])
        (self.k / "enabled").write_text("")
        done = self.p.klipper_mode("off")
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertEqual(len(done.stdout.splitlines()), 2)
        self.assertIn("press OK", done.stdout)
        self.assertTrue((self.k / "enabled.off").exists())
        self.assertFalse((self.k / "enabled").exists())
        self.assertEqual(self.p.events(), ["reboot"])

    def test_uninstall(self):
        (self.k / "enabled").write_text("")
        done = self.p.klipper_mode("uninstall")
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        self.assertEqual((self.p.root / "opt/auto_run.sh").read_text(), FAKE_AUTO_RUN)
        self.assertEqual((self.p.root / "etc/dnsmasq.conf").read_text(), FAKE_DNSMASQ)
        self.assertEqual((self.p.root / "opt/auto_run.sh").stat().st_mode & 0o777, 0o755)
        self.assertFalse((self.k / "enabled").exists())
        self.assertIn("rm -r /opt/klipper", done.stdout)
        self.assertIn("reboot", self.p.events())


if __name__ == "__main__":
    unittest.main()
