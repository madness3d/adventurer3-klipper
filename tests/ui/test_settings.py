# SPDX-License-Identifier: AGPL-3.0-only
"""The nozzle rating (240 or 265), the limits that follow it and the settings file."""
import os
import unittest

from ui_driver import Ui


class Settings(Ui):
    def write(self, name, text):
        with open(os.path.join(self.dir, name), "w", newline="") as f:
            f.write(text)

    def conf(self, *lines):
        self.write("ffui.conf", "".join(line + "\n" for line in lines))

    def stock(self, text):
        self.write("select-extruder", text)

    def saved(self):
        with open(os.path.join(self.dir, "ffui.conf")) as f:
            return dict(line.rstrip("\n").split("=", 1) for line in f)

    def values(self, *keys):
        i = self.info()
        return [int(i[k]) for k in keys]

    def rating(self):
        return self.values("rating")[0]

    def printer(self, target=0, state="standby"):
        self.mr.status["extruder"] = {"temperature": float(target), "target": target}
        self.mr.status["print_stats"] = {"state": state, "filename": "a.gcode"}
        self.cmd("poll")


class RatingSource(Settings):
    def test_from_conf(self):
        for r in (240, 265):
            with self.subTest(r):
                self.conf(f"nozzle_rating={r}")
                self.assertEqual(self.rating(), r)
                self.stop()

    def test_from_the_stock_file(self):
        for text, r in (("0.4-240", 240), ("0.4-265", 265), ("0.4-240\n", 240), ("0.4-265\n", 265), ("0.6-265\r\n", 265)):
            with self.subTest(text):
                self.stock(text)
                self.assertEqual(self.rating(), r)
                self.stop()

    def test_conf_wins(self):
        for r, text in ((240, "0.4-265"), (265, "0.4-240")):
            with self.subTest(r):
                self.conf(f"nozzle_rating={r}")
                self.stock(text)
                self.assertEqual(self.rating(), r)
                self.stop()

    def test_nothing_known_is_240(self):
        self.assertEqual(self.rating(), 240)

    def test_strange_stock_file_is_240(self):
        for text in ("", "\n", "265", "0.4-", "0.4-300", "0.4-2650", "0.4-265x", "0.4_265", "0.4-265-", "-" * 200, "\n0.4-265"):
            with self.subTest(text):
                self.stock(text)
                self.assertEqual(self.rating(), 240)
                self.stop()

    def test_strange_conf_value_falls_through(self):
        self.stock("0.4-265")
        for v in ("", "0", "250", "275", "2650", "240C", "high"):
            with self.subTest(v):
                self.conf("nozzle_rating=" + v)
                self.assertEqual(self.rating(), 265)
                self.stop()

    def test_the_stock_file_is_only_read(self):
        self.stock("0.4-265")
        self.cmd("screen SCR_MORE")
        self.tap("B_RATE_240")
        with open(os.path.join(self.dir, "select-extruder")) as f:
            self.assertEqual(f.read(), "0.4-265")


class HighestTarget(Settings):
    CASES = ((240, 250), (265, 275))

    def test_heat_screen(self):
        for r, top in self.CASES:
            with self.subTest(r):
                self.conf(f"nozzle_rating={r}")
                self.printer(target=top - 7)
                self.cmd("screen SCR_HEAT")
                targets = []
                for _ in range(3):
                    self.tap("B_EXT_P")
                    targets += self.values("target")
                self.assertEqual(targets, [top - 2, top, top])
                self.assertEqual(self.values("max"), [top])
                self.stop()

    def test_print_screen(self):
        for r, top in self.CASES:
            with self.subTest(r):
                self.conf(f"nozzle_rating={r}")
                self.printer(target=top - 5, state="printing")
                self.cmd("screen SCR_PRINT")
                self.tap("B_JT0")
                self.tap("B_ADJ_UP")
                self.assertEqual(self.values("target"), [top])
                self.assertEqual(self.cmd("tap B_ADJ_UP"), "disabled")
                self.stop()

    def test_preset_editor(self):
        for r, top in self.CASES:
            with self.subTest(r):
                self.conf(f"nozzle_rating={r}", f"petg_nozzle={top - 5}", "petg_bed=0")
                self.printer(target=top - 5)
                self.cmd("screen SCR_HEAT")
                self.tap("B_PRESET1")  # the active one: opens the editor
                self.assertEqual(self.values("edit"), [top - 5])
                self.tap("B_ED_NP")
                self.tap("B_ED_NP")
                self.assertEqual(self.values("edit"), [top])
                self.tap("B_ED_SAVE")
                self.assertEqual(self.saved()["petg_nozzle"], str(top))
                self.stop()

    def test_a_target_above_the_limit_goes_down_step_by_step(self):
        self.conf("nozzle_rating=240")
        self.printer(target=265)
        self.cmd("screen SCR_HEAT")
        self.tap("B_EXT_P")
        self.assertEqual(self.values("target"), [265])  # + never lowers it
        self.tap("B_EXT_M")
        self.assertEqual(self.values("target"), [260])

    def test_over_the_rating(self):
        for r, over in ((240, 1), (265, 0)):
            with self.subTest(r):
                self.conf(f"nozzle_rating={r}")
                self.printer(target=245)
                self.assertEqual(self.values("over"), [over])
                self.printer(target=r)  # the rating itself is allowed
                self.assertEqual(self.values("over"), [0])
                self.stop()


class Presets(Settings):
    def test_defaults(self):
        for r, petg in ((240, 240), (265, 250)):
            with self.subTest(r):
                self.conf(f"nozzle_rating={r}")
                self.assertEqual(self.values("pla", "petg"), [220, petg])
                self.stop()

    def test_default_follows_the_stock_file_too(self):
        self.assertEqual(self.values("petg"), [240])
        self.stop()
        self.stock("0.4-265")
        self.assertEqual(self.values("petg"), [250])

    def test_from_conf_up_to_the_highest_target(self):
        lines = ["nozzle_rating=240", "petg_nozzle=260", "pla_nozzle=245"]
        for order in (lines, lines[::-1]):
            with self.subTest(order):
                self.conf(*order)
                self.assertEqual(self.values("pla", "petg"), [245, 250])
                self.stop()

    def test_from_conf_with_265(self):
        lines = ["nozzle_rating=265", "petg_nozzle=270"]
        for order in (lines, lines[::-1]):
            with self.subTest(order):
                self.conf(*order)
                self.assertEqual(self.values("petg"), [270])
                self.stop()

    def test_from_conf_with_the_stock_rating(self):
        self.stock("0.4-265")
        self.conf("petg_nozzle=260")
        self.assertEqual(self.values("petg"), [260])


class Selector(Settings):
    def choose(self, r):
        self.cmd("screen SCR_MORE")
        self.tap(f"B_RATE_{r}")

    def test_theme_does_not_save_a_rating_that_was_not_chosen(self):
        for text in ("0.4-265", None):
            with self.subTest(text):
                if text:
                    self.stock(text)
                else:
                    os.remove(os.path.join(self.dir, "select-extruder"))
                self.cmd("screen SCR_MORE")
                self.tap("B_THEME_LIGHT")
                self.assertEqual(self.saved()["theme"], "light")
                self.assertNotIn("nozzle_rating", self.saved())
                self.stop()

    def test_theme_keeps_a_rating_from_conf(self):
        self.conf("nozzle_rating=265")
        self.cmd("screen SCR_MORE")
        self.tap("B_THEME_LIGHT")
        self.assertEqual(self.saved()["nozzle_rating"], "265")

    def test_choice_is_saved_and_read_back(self):
        self.stock("0.4-240")
        self.choose(265)
        self.assertEqual(self.saved()["nozzle_rating"], "265")
        self.stop()
        self.assertEqual(self.values("rating", "max"), [265, 275])

    def test_choosing_the_assumed_one_saves_it_too(self):
        self.choose(240)
        self.assertEqual(self.saved()["nozzle_rating"], "240")

    def test_240_lowers_a_preset_and_265_does_not_raise_it(self):
        self.conf("nozzle_rating=265", "petg_nozzle=250")
        self.choose(240)
        self.assertEqual(self.values("pla", "petg"), [220, 240])
        self.assertEqual(self.info()["toast"], "PETG preset is now 240°")
        self.assertEqual(self.saved()["petg_nozzle"], "240")
        self.choose(265)
        self.assertEqual(self.values("rating", "petg"), [265, 240])

    def test_tells_which_presets_were_lowered(self):
        for lang, pla, petg, toast in (("en", 250, 230, "PLA preset is now 240°"),
                                       ("en", 250, 260, "Both presets are now 240°"),
                                       ("fi", 220, 250, "PETG-esiasetus on nyt 240°"),
                                       ("fi", 250, 260, "Esiasetukset ovat nyt 240°"),
                                       ("en", 240, 240, "")):
            with self.subTest(toast):
                self.conf("lang=" + lang, "nozzle_rating=265", f"pla_nozzle={pla}", f"petg_nozzle={petg}")
                self.choose(240)
                self.assertEqual(self.info()["toast"], toast)
                self.assertEqual(self.values("pla", "petg"), [min(pla, 240), min(petg, 240)])
                self.stop()

    def test_an_active_target_is_not_touched(self):
        for state in ("standby", "printing", "paused"):
            with self.subTest(state):
                self.conf("nozzle_rating=265")
                self.printer(target=250, state=state)
                self.choose(240)
                self.assertEqual(self.values("rating", "target", "want", "over"), [240, 250, -1, 1])
                self.assertEqual(self.sent(), [])
                self.stop()


if __name__ == "__main__":
    unittest.main()
