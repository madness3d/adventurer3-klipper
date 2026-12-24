#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Scenarios for printer.cfg in Klipper batch mode. usage: check.py KLIPPER_DIR MCU_DICT"""
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PRINTER_CFG = os.path.join(HERE, "..", "..", "host", "config", "printer.cfg")
KLIPPER = DICTIONARY = None
PAUSE_S = 0.5

MESSAGE = "Nozzle height not measured yet. On the screen: Calibrate > Nozzle height"
MEASURED = "151.3"
START = "START_PRINT BED_TEMP=60 EXTRUDER_TEMP=210\n"

# Heating and movement commands that must not run before the calibration check
TRAPPED = ("M104", "M109", "M140", "M190", "G0", "G1", "G28")
TRAPS = "".join(
    f"[gcode_macro {cmd}]\nrename_existing: {cmd[0]}99{cmd[1:]}\n"
    f"gcode:\n  {{action_raise_error(\"TRAP {cmd}\")}}\n\n" for cmd in TRAPPED)

MESH = """
#*# <---------------------- SAVE_CONFIG ---------------------->
#*# DO NOT EDIT THIS BLOCK OR BELOW. The contents are auto-generated.
#*#
#*# [bed_mesh default]
#*# version = 1
#*# points =
#*# 	  -0.2, -0.1, -0.1
#*# 	  -0.1, 0.0, -0.1
#*# 	  -0.2, -0.1, -0.2
#*# x_count = 3
#*# y_count = 3
#*# mesh_x_pps = 2
#*# mesh_y_pps = 2
#*# algo = lagrange
#*# tension = 0.2
#*# min_x = 9.0
#*# max_x = 149.0
#*# min_y = 9.0
#*# max_y = 149.0
"""


class PrinterCfg(unittest.TestCase):
    def setUp(self):
        self.home = tempfile.mkdtemp(prefix="ffa3-klipper-")
        self.addCleanup(shutil.rmtree, self.home)
        self.config_dir = os.path.join(self.home, "printer_data", "config")
        os.makedirs(os.path.join(self.home, "printer_data", "gcodes"))
        os.makedirs(self.config_dir)
        shutil.copy(os.path.join(HERE, "client.cfg"), os.path.join(self.config_dir, "fluidd.cfg"))
        shutil.copy(os.path.join(HERE, "test.cfg"), self.config_dir)
        self.cfg = os.path.join(self.config_dir, "printer.cfg")

    def klippy(self, gcode, endstop=None, extra="", saved="", z_offset=None, reuse=False):
        """Run G-code; returns (exit code, log)."""
        if not reuse:
            with open(PRINTER_CFG) as f:
                text = f.read()
            if endstop:
                self.assertIn("\nposition_endstop: 148\n", text)
                text = text.replace("\nposition_endstop: 148\n", f"\nposition_endstop: {endstop}\n")
            text = text.replace("[include fluidd.cfg]\n",
                                "[include fluidd.cfg]\n[include test.cfg]\n")
            with open(self.cfg, "w") as f:
                f.write(text + "\n" + extra + saved)
        if z_offset is not None:
            with open(os.path.join(self.config_dir, "variables.cfg"), "w") as f:
                f.write(f"[Variables]\nz_offset = {z_offset}\n")
        return self.run_klippy(gcode)

    def run_klippy(self, gcode):
        """gcode is a string, or a list of strings sent PAUSE_S apart: delayed_gcode and
        output updates only happen while time passes, so those need a pipe, not a file."""
        chunks = [gcode] if isinstance(gcode, str) else gcode
        script = os.path.join(self.home, "test.gcode")
        if os.path.exists(script):
            os.remove(script)
        if isinstance(gcode, str):
            with open(script, "w") as f:
                f.write(gcode)
        else:
            os.mkfifo(script)
        log_path = os.path.join(self.home, "klippy.log")
        with open(log_path, "w") as log:
            klippy = subprocess.Popen(
                [sys.executable, os.path.join(KLIPPER, "klippy", "klippy.py"), self.cfg,
                 "-i", script, "-o", os.path.join(self.home, "output"), "-d", DICTIONARY, "-v"],
                stdout=log, stderr=subprocess.STDOUT,
                env=dict(os.environ, HOME=self.home, PYTHONDONTWRITEBYTECODE="1"))
        self.addCleanup(klippy.kill)
        if not isinstance(gcode, str):
            self.feed(script, chunks)
        code = klippy.wait(timeout=40)
        with open(log_path) as f:
            return code, f.read()

    def feed(self, fifo, chunks):
        with open(fifo, "w") as pipe:  # blocks until klippy opens it
            for chunk in chunks:
                pipe.write(chunk)
                pipe.flush()
                time.sleep(PAUSE_S)

    def passes(self, gcode, **kwargs):
        code, log = self.klippy(gcode, **kwargs)
        self.assertEqual(code, 0, log[-4000:])
        self.assertNotIn("TEST FAILED", log)
        return log

    def fails(self, gcode, message, **kwargs):
        code, log = self.klippy(gcode, **kwargs)
        self.assertNotEqual(code, 0, log[-4000:])
        self.assertIn(message, log)
        return log

    def test_config_loads(self):
        log = self.passes("G4 P2000\nM400\n")
        self.assertNotIn("Config error", log)

    def test_unmeasured_blocks_before_heating_and_movement(self):
        for command in (START, "CHAMBER_PREHEAT\n"):
            with self.subTest(command=command):
                log = self.fails(command, MESSAGE, extra=TRAPS)
                self.assertNotIn("TRAP ", log)

    def test_traps_work(self):
        self.fails(START, "TRAP M140", endstop=MEASURED, extra=TRAPS)

    def test_print_without_mesh(self):
        self.passes(START + "_TEST_ASSERT WHAT=mesh IS=\nG1 X50 Y50 Z0.2 F3000\n"
                    "END_PRINT\n", endstop=MEASURED)

    def test_print_with_saved_mesh(self):
        self.passes(START + "_TEST_ASSERT WHAT=mesh IS=default\nEND_PRINT\n",
                    endstop=MEASURED, saved=MESH)

    def test_chamber_preheat_when_measured(self):
        self.passes("CHAMBER_PREHEAT MINUTES=1\nCHAMBER_PREHEAT_WAIT\n" + START + "END_PRINT\n",
                    endstop=MEASURED)

    def test_end_print_lift(self):
        top = float(MEASURED) - 0.5
        for z_offset in (0.0, 0.2, -0.2):
            for start, expected in ((20, 25), (148, top), (151, 151 + z_offset)):
                with self.subTest(start=start, z_offset=z_offset):
                    gcode = (f"SET_GCODE_OFFSET Z={z_offset}\nG28\nG1 Z{start} F600\n"
                             "M104 S200\nEND_PRINT\n")
                    if start == 20:
                        expected += z_offset
                    gcode += f"_TEST_ASSERT WHAT=z MIN={expected} MAX={expected}\n"
                    self.passes(gcode, endstop=MEASURED)

    def test_fan(self):
        steps = (("", 0), ("M106 S255", 1), ("M107", 0), ("M104 S200\n_HEATBREAK", 0.5),
                 ("M106 S64", 0.5), ("M106 S204", 0.8), ("M107", 0.5), ("M106 P1 S255", 0.5),
                 ("M104 S0\n_HEATBREAK", 0))
        chunks = []
        for command, speed in steps:
            chunks += [f"{command}\nM400\n",
                       f"_TEST_ASSERT WHAT=fan MIN={speed} MAX={speed}\n"]
        log = self.passes(chunks)
        self.assertEqual(log.count("TEST PASSED: fan"), len(steps))

    def test_fan_quick_commands(self):
        # the loop is stopped, so M106 and M107 have to get it right by themselves
        for heat, off in (("M104 S200\n", 0.5), ("", 0)):
            for pair, speed in (("M106 S255\nM107", off), ("M107\nM106 S255", 1)):
                with self.subTest(hot=bool(heat), pair=pair):
                    # the empty chunks are waits: the reported speed follows the commands late
                    log = self.passes(["UPDATE_DELAYED_GCODE ID=_HEATBREAK_LOOP DURATION=0\n"
                                       f"{heat}{pair}\nM400\n", "", "", "",
                                       f"_TEST_ASSERT WHAT=fan MIN={speed} MAX={speed}\n"])
                    self.assertIn("TEST PASSED: fan", log)

    def test_calibration_state(self):
        # the delayed macro runs 1 s after start
        for endstop, z_set, z_top in ((None, "0", "148.0"), (MEASURED, "1", MEASURED)):
            with self.subTest(endstop=endstop):
                self.passes(["G4 P10\n", "", "", f"_TEST_ASSERT WHAT=z_set IS={z_set}\n"
                             f"_TEST_ASSERT WHAT=z_top IS={z_top}\n"
                             "_TEST_ASSERT WHAT=z_max IS=154.0\n"], endstop=endstop)

    def measure(self, steps):
        return "G28\nG1 Z5 F600\nZ_ENDSTOP_CALIBRATE\n" + "TESTZ Z=-1\n" * steps + "ACCEPT\n"

    def test_nozzle_height_measurement(self):
        # from Z5 down to -4 (endstop 152) and to -6, the lowest step (endstop 154)
        for steps, result in ((9, "152.000"), (11, "154.000")):
            with self.subTest(result=result):
                log = self.passes(self.measure(steps))
                self.assertIn(f"stepper_z: position_endstop: {result}", log)

    def test_save_config_then_print(self):
        self.klippy(self.measure(9) + "SAVE_CONFIG\n")
        with open(self.cfg) as f:
            self.assertIn("#*# position_endstop = 152.000", f.read())
        self.passes(START + "END_PRINT\n", reuse=True)


if __name__ == "__main__":
    KLIPPER, DICTIONARY = (os.path.abspath(p) for p in sys.argv[1:3])
    del sys.argv[1:3]
    unittest.main()
