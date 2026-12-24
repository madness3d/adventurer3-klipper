# SPDX-License-Identifier: AGPL-3.0-only
"""The restart decision and the address repair of host/ffa3-autoconnect.py."""
import importlib.util
import os
import sys
import unittest
from unittest import mock

from stubs import REPO

sys.dont_write_bytecode = True  # no __pycache__ inside host/
spec = importlib.util.spec_from_file_location(
    "autoconnect", os.path.join(REPO, "host", "ffa3-autoconnect.py"))
auto = importlib.util.module_from_spec(spec)
spec.loader.exec_module(auto)

LOST = "Lost communication with MCU 'mcu'\nOnce the underlying issue is corrected"
LINK_MESSAGES = (LOST, "mcu 'mcu': Unable to connect", "Failed automated reset of MCU 'mcu'",
                 "Unable to open serial port: /run/ffa3/mcu")
OTHER_MESSAGES = ("Heater extruder not heating at expected rate", "ADC out of range",
                  "MCU 'mcu' shutdown: Thermocouple reader fault",
                  "Verify heater heater_bed: heating too slow", "MCU 'mcu' shutdown: Timer too close")


def decide(message=LOST, state="shutdown", tries=0, since=1e9, answers=True):
    info = {"state": state, "state_message": message}
    return auto.should_restart(info, tries, since, lambda: answers)


class Decision(unittest.TestCase):
    def test_link_loss_restarts(self):
        for message in LINK_MESSAGES:
            for state in ("error", "shutdown"):
                self.assertTrue(decide(message, state), message)

    def test_faults_never_restart(self):
        for message in OTHER_MESSAGES:
            self.assertFalse(decide(message), message)

    def test_other_states_never_restart(self):
        for state in ("ready", "startup", ""):
            self.assertFalse(decide(state=state))

    def test_back_off_after_three_tries(self):
        for tries in range(3):
            self.assertFalse(decide(tries=tries, since=44))
            self.assertTrue(decide(tries=tries, since=45))
        self.assertFalse(decide(tries=3, since=599))
        self.assertTrue(decide(tries=3, since=600))

    def test_not_when_the_printer_does_not_answer(self):
        self.assertFalse(decide(answers=False))

    def test_no_ping_unless_due(self):
        ping = mock.Mock()
        auto.should_restart({"state": "ready"}, 0, 1e9, ping)
        ping.assert_not_called()


class Address(unittest.TestCase):
    def commands(self, shown):
        with mock.patch.object(auto.subprocess, "run") as run, mock.patch.object(auto, "log"):
            run.return_value.stdout = shown
            auto.restore_address("eth7")
        return [call.args[0] for call in run.call_args_list]

    def test_present_address_is_left_alone(self):
        self.assertEqual(len(self.commands("2: eth7    inet 10.10.100.2/24 scope global eth7\n")), 1)

    def test_missing_address_is_put_back(self):
        self.assertEqual(self.commands("")[1],
                         ["ip", "addr", "replace", "10.10.100.2/24", "dev", "eth7"])

    def test_missing_ip_command_does_not_crash(self):
        with mock.patch.object(auto.subprocess, "run", side_effect=FileNotFoundError), \
                mock.patch.object(auto, "log") as log:
            auto.restore_address("eth7")
        log.assert_called_once()


if __name__ == "__main__":
    unittest.main()
