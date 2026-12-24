# SPDX-License-Identifier: AGPL-3.0-only
"""The host preview compiles without warnings and renders every state."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "ui"))
import preview  # noqa: E402

NEW = ["e1_cal_menu", "e3_cal_menu_unmeasured", "i1_ztop_intro_unmeasured", "i2_ztop_intro_measured", "i4_ztop_adjust", "j3_move",
       "h4_more_240", "j5_heat_over"]


class PreviewTest(unittest.TestCase):
    def test_compiles_and_renders_all_states(self):
        with tempfile.TemporaryDirectory() as tmp:
            names = preview.render(tmp)  # -Werror: a warning fails here
            combos = ("dark_en", "dark_fi", "light_en", "light_fi")
            states = {n.rsplit("_", 2)[0] for n in names}
            self.assertEqual(sorted(names), sorted(f"{s}_{c}" for s in states for c in combos))
            wanted = NEW + [s for _, four in preview.README.values() for s in four]
            self.assertEqual(set(wanted) - states, set())
            for n in names:
                self.assertEqual(os.path.getsize(os.path.join(tmp, n + ".raw")), preview.W * preview.H * 2, n)


if __name__ == "__main__":
    unittest.main()
