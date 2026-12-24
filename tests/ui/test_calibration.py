# SPDX-License-Identifier: AGPL-3.0-only
"""The nozzle height calibration, the Calibrate menu and the Z+ limit, against a fake Moonraker."""
import os
import subprocess
import tempfile
import unittest

from fake_moonraker import FakeMoonraker

HERE = os.path.dirname(os.path.abspath(__file__))
UI = os.path.join(HERE, "..", "..", "ui")

START = ("SET_IDLE_TIMEOUT TIMEOUT=1800\nM140 S50\nG90\nSET_GCODE_OFFSET Z=0\nBED_MESH_CLEAR\nG28\n"
         "G1 X79 Y79 F3000\nG1 Z5 F600")
ZVAR = "SAVE_VARIABLE VARIABLE=z_offset VALUE=0\n"
MESH_REMOVE = "BED_MESH_PROFILE REMOVE=default\n"
CANCEL = "SET_GCODE_OFFSET Z=0.000\nM140 S0\nSET_IDLE_TIMEOUT TIMEOUT=600\nG91\nG1 Z10 F600\nG90"
CAL_INTRO, CAL_END = "0", "8"


def setUpModule():
    global TMP, DRIVER
    TMP = tempfile.TemporaryDirectory()
    DRIVER = os.path.join(TMP.name, "driver")
    subprocess.run(["gcc", "-std=gnu99", "-O1", "-Wall", "-Wextra", "-Werror", "-I", UI, os.path.join(HERE, "driver.c"),
                    "-o", DRIVER], check=True)


def tearDownModule():
    TMP.cleanup()


class Ui(unittest.TestCase):
    def setUp(self):
        self.mr = FakeMoonraker()
        self.addCleanup(self.mr.close)
        self.p = subprocess.Popen([DRIVER, str(self.mr.port)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.addCleanup(self.stop)

    def stop(self):
        self.p.stdin.close()
        self.p.wait(timeout=10)
        self.p.stdout.close()

    def cmd(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        while True:
            out = self.p.stdout.readline()
            self.assertTrue(out, "driver ended")
            if out.startswith("@ "):
                return out[2:].rstrip("\n")

    def info(self):
        head, enabled = self.cmd("info").split("|enabled=")
        head, toast = head.split(" toast=")
        d = dict(kv.split("=") for kv in head.split())
        d.update(toast=toast, enabled=set(filter(None, enabled.split(","))))
        return d

    def tap(self, name):
        self.assertEqual(self.cmd("tap " + name), "ok", name)

    def sent(self):
        """Sends what is queued; the scripts since the last call."""
        self.cmd("run")
        new, self.mr.scripts = self.mr.scripts, []
        return new

    def open(self, screen="SCR_CAL"):
        self.cmd("poll")
        self.cmd("screen " + screen)

    def to_adjust(self):
        """Menu -> nozzle height -> Start -> heated -> the probe is running."""
        self.open()
        self.tap("B_CAL_TOP")
        self.tap("B_CAL_START")
        self.assertEqual(self.sent(), [START])
        self.cmd("poll")
        self.assertEqual(self.sent(), ["Z_ENDSTOP_CALIBRATE"])
        self.cmd("poll")

    def at(self, z):
        self.mr.probe(z)
        self.cmd("poll")
        return self.info()["enabled"]


class NozzleHeight(Ui):
    def test_query_asks_for_the_macro(self):
        self.cmd("poll")
        self.assertIn("&gcode_macro%20_CALIBRATION=z_set,z_top,z_max", self.mr.queries[0])

    def test_steps(self):
        self.to_adjust()
        # top row up, bottom row down; start below the start height so that all six are allowed
        self.at(0.0)
        for button, d in zip(range(6), ["+1.000", "+0.100", "+0.010", "-1.000", "-0.100", "-0.010"]):
            self.tap(f"B_ZS{button}")
            self.assertEqual(self.sent(), ["TESTZ Z=" + d])
            self.cmd("poll")

    def save(self, **change):
        self.mr.status.update(change)
        for key in [k for k, v in change.items() if v is None]:
            del self.mr.status[key]
        self.to_adjust()
        self.tap("B_ZS3")
        self.sent()
        self.cmd("poll")
        self.tap("B_CAL_SAVE")
        scripts = self.sent()
        self.assertEqual(self.info()["toast"], "Nozzle height saved, Klipper restarts")
        return scripts

    def test_save_with_mesh_and_variables(self):
        self.assertEqual(self.save(), ["ACCEPT\n" + ZVAR + MESH_REMOVE + "SAVE_CONFIG"])

    def test_save_without_mesh(self):
        self.assertEqual(self.save(bed_mesh={"profiles": {}}), ["ACCEPT\n" + ZVAR + "SAVE_CONFIG"])

    def test_save_without_save_variables(self):
        self.assertEqual(self.save(save_variables=None), ["ACCEPT\n" + MESH_REMOVE + "SAVE_CONFIG"])

    def test_cancel(self):
        self.to_adjust()
        self.tap("B_CAL_CANCEL")
        self.assertEqual(self.sent(), ["ABORT\n" + CANCEL])
        self.assertEqual(self.info()["phase"], CAL_INTRO)

    def test_cancel_while_the_probe_starts(self):
        self.open()
        self.tap("B_CAL_TOP")
        self.tap("B_CAL_START")
        self.sent()
        self.cmd("poll")
        self.tap("B_CAL_CANCEL")  # Z_ENDSTOP_CALIBRATE is still on its way
        self.assertEqual(self.sent(), ["Z_ENDSTOP_CALIBRATE", "ABORT\n" + CANCEL])

    def test_limits(self):
        self.to_adjust()
        down, up = {"B_ZS3", "B_ZS4", "B_ZS5"}, {"B_ZS0", "B_ZS1", "B_ZS2"}
        self.assertEqual(self.at(-5.99) & down, set())
        self.assertEqual(self.at(-5.98) & down, {"B_ZS5"})
        self.assertEqual(self.at(4.99) & up, set())
        self.assertEqual(self.at(4.98) & up, {"B_ZS2"})

    def heights(self, z_top, z_max):
        macro = {"z_set": 1, "z_top": z_top}
        if z_max is not None:
            macro["z_max"] = z_max
        self.mr.status["gcode_macro _CALIBRATION"] = macro
        self.to_adjust()

    def test_stops_at_position_max(self):
        self.heights(152.0, 154.0)  # -2.00 saves 154.000
        self.assertEqual(self.at(-1.99) & {"B_ZS3", "B_ZS4", "B_ZS5"}, {"B_ZS5"})
        self.assertIn("B_ZS3", self.at(-1.0))  # -1 ends exactly at the limit
        self.assertNotIn("B_ZS3", self.at(-1.5))
        at_limit = self.at(-2.0)
        self.assertNotIn("B_ZS5", at_limit)
        self.assertIn("B_CAL_SAVE", at_limit)
        self.assertNotIn("B_CAL_SAVE", self.at(-2.01))  # moved there from elsewhere

    def test_position_max_far_away_keeps_the_usual_limit(self):
        self.heights(148.0, 154.0)
        self.assertEqual(self.at(-5.98) & {"B_ZS3", "B_ZS4", "B_ZS5"}, {"B_ZS5"})
        self.assertNotIn("B_ZS5", self.at(-5.99))

    def test_without_position_max_keeps_the_usual_limit(self):
        self.heights(152.0, None)
        self.assertIn("B_ZS5", self.at(-5.98))
        self.assertNotIn("B_ZS5", self.at(-5.99))

    def test_save_needs_a_lowered_nozzle_and_a_probe(self):
        self.to_adjust()
        self.assertNotIn("B_CAL_SAVE", self.info()["enabled"])  # still at 5
        self.assertIn("B_CAL_SAVE", self.at(4.99))
        self.assertNotIn("B_CAL_SAVE", self.at(None))

    def test_save_waits_for_the_moves(self):
        self.to_adjust()
        self.tap("B_ZS3")
        self.sent()
        self.cmd("poll")
        self.tap("B_ZS5")
        self.tap("B_CAL_SAVE")
        self.assertEqual(self.sent(), ["TESTZ Z=-0.010"])
        self.cmd("poll")
        self.assertEqual(self.sent(), ["ACCEPT\n" + ZVAR + MESH_REMOVE + "SAVE_CONFIG"])

    def test_failed_move_drops_the_waiting_save(self):
        self.to_adjust()
        self.tap("B_ZS3")
        self.sent()
        self.cmd("poll")
        self.mr.fail = "TESTZ"
        self.tap("B_ZS5")
        self.tap("B_CAL_SAVE")
        self.sent()
        self.cmd("poll")
        self.assertEqual(self.sent(), [])
        self.assertEqual(self.info()["commit"], "0")

    def test_probe_ended_elsewhere(self):
        self.to_adjust()
        self.mr.probe(None)
        for _ in range(3):
            self.cmd("poll")
        self.assertEqual(self.info()["toast"], "The measurement was stopped outside this screen")
        self.assertEqual(self.sent(), [CANCEL])

    def test_back_goes_to_the_menu(self):
        self.open()
        menu = self.info()["screen"]
        self.tap("B_CAL_TOP")
        self.tap("B_BACK")
        self.assertEqual(self.info()["screen"], menu)


class Menu(Ui):
    def enabled(self, macro):
        if macro is None:
            del self.mr.status["gcode_macro _CALIBRATION"]
        else:
            self.mr.status["gcode_macro _CALIBRATION"] = macro
        self.open()
        return self.info()

    def test_not_measured_disables_the_other_cards(self):
        i = self.enabled({"z_set": 0, "z_top": 148})
        self.assertIn("B_CAL_TOP", i["enabled"])
        self.assertEqual(i["enabled"] & {"B_CAL_MESH", "B_CAL_Z"}, set())

    def test_without_the_macro_counts_as_measured(self):
        i = self.enabled(None)
        self.assertEqual(i["z_set"], "1")
        self.assertLessEqual({"B_CAL_TOP", "B_CAL_MESH", "B_CAL_Z"}, i["enabled"])


class MoveUp(Ui):
    def move_screen(self, z, z_top=152.0):
        self.mr.status["toolhead"]["position"] = [79, 79, z, 0]
        self.mr.status["gcode_macro _CALIBRATION"]["z_top"] = z_top
        self.open("SCR_MOVE")
        self.tap("B_STEP2")  # 10 mm

    def test_up_ends_at_the_endstop_height(self):
        self.move_screen(151.5)
        self.tap("B_ZP")
        self.assertEqual(self.sent(), ["G91\nG1 Z0.500 F600\nG90"])
        self.tap("B_ZP")  # before the next status: already counted
        self.assertEqual(self.sent(), [])
        self.assertEqual(self.info()["toast"], "Already at the top")

    def test_less_than_a_twentieth_left(self):
        self.move_screen(150.46, z_top=150.5)
        self.tap("B_ZP")
        self.assertEqual(self.sent(), [])

    def test_down_and_far_from_the_top_are_unchanged(self):
        self.move_screen(100)
        self.tap("B_ZP")
        self.tap("B_ZM")
        self.assertEqual(self.sent(), ["G91\nG1 Z10.0 F600\nG90", "G91\nG1 Z-10.0 F600\nG90"])

    def test_no_known_height_no_limit(self):
        self.move_screen(151.5, z_top=0)
        self.tap("B_ZP")
        self.assertEqual(self.sent(), ["G91\nG1 Z10.0 F600\nG90"])


class MeshStart(Ui):
    def test_mesh_probe_stays_below_one_millimetre(self):
        self.mr.status["bed_mesh"] = {"profiles": {}}
        self.open()
        self.tap("B_CAL_MESH")
        self.tap("B_CAL_START")
        self.sent()
        self.cmd("poll")
        self.assertEqual(self.sent(), ["BED_MESH_CALIBRATE METHOD=manual"])
        self.assertIn("B_ZS1", self.at(0.98))  # +0.01
        self.assertNotIn("B_ZS1", self.at(0.99))


if __name__ == "__main__":
    unittest.main()
