# SPDX-License-Identifier: AGPL-3.0-only
"""The OrcaSlicer presets."""
import glob
import json
import os
import unittest

from stubs import REPO

ORCA = os.path.join(REPO, "orca")
MACHINE = "Adventurer 3 Lite Klipper"
PROCESS = "0.20mm Standard @" + MACHINE
FILAMENT = "Generic PLA @" + MACHINE


class Presets(unittest.TestCase):
    def setUp(self):
        self.presets = {}
        for path in glob.glob(os.path.join(ORCA, "*.json")):
            with open(path) as f:
                preset = json.load(f)
            self.assertEqual(os.path.basename(path), preset["name"] + ".json")
            self.presets[preset["name"]] = preset

    def test_names_and_references(self):
        self.assertEqual(set(self.presets), {MACHINE, PROCESS, FILAMENT})
        machine, process, filament = (self.presets[n] for n in (MACHINE, PROCESS, FILAMENT))
        self.assertEqual(machine["printer_settings_id"], MACHINE)
        self.assertEqual(machine["default_print_profile"], PROCESS)
        self.assertEqual(machine["default_filament_profile"], [FILAMENT])
        self.assertEqual(process["print_settings_id"], PROCESS)
        self.assertEqual(filament["filament_settings_id"], [FILAMENT])
        self.assertEqual(process["compatible_printers"], [MACHINE])
        self.assertEqual(filament["compatible_printers"], [MACHINE])

    def test_nothing_private_and_safe_values(self):
        for preset in self.presets.values():
            self.assertNotIn("192.168", json.dumps(preset))
        machine = self.presets[MACHINE]
        self.assertEqual(machine["print_host"], "")
        self.assertEqual(machine["printable_height"], "148")
        self.assertEqual(machine["change_filament_gcode"], "")
        self.assertIn("START_PRINT ", machine["machine_start_gcode"])


if __name__ == "__main__":
    unittest.main()
