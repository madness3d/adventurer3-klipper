#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Adventurer 3 Lite: reconnect Klipper when the printer is switched back on.

Installed as /usr/local/bin/ffa3-autoconnect, run by ffa3-autoconnect.service.

The motion board is reached through two socat bridges (printer: ttyS1 <-> TCP
10.10.100.254:5038, host: TCP <-> pty). Switching the printer off leaves
Klipper in "shutdown: Lost communication with MCU" or, when Klipper started
without the printer, "error: mcu 'mcu': Unable to connect". Both need a
FIRMWARE_RESTART once the printer is back. This script sends it when:
  * Klipper is in error/shutdown with a link-loss message only (a heater or
    thermal shutdown is left for a person to read and clear), and
  * the printer's Linux answers ping on the wired link.
The host bridge uses wait-slave, so it holds no TCP connection while Klipper is
in error: ping is the only harmless "printer is on" test (a TCP probe would
take the printer socat's single connection).

With the printer plugged straight into the host, turning it off drops the link
and the network manager may remove the host's 10.10.100.2 address, so the
address is put back before each ping.

A FIRMWARE_RESTART issued while the link was closed cannot reset a board that
kept its power; the reconnect then fails with "Failed automated reset", which
is matched too, and the next attempt (link open now) succeeds. Attempts back
off from 45 s to 10 min after three failures in a row, e.g. when the board
runs the stock firmware again after the Flashforge UI's "repair".
"""
import argparse
import json
import re
import subprocess
import sys
import time
import urllib.request

MOONRAKER = "http://127.0.0.1:7125"
PRINTER_IP = "10.10.100.254"
HOST_ADDRESS = "10.10.100.2/24"
POLL_S = 2  # short, so little time is lost after the printer comes back
RETRY_S = 45
SLOW_RETRY_S = 600
FAST_TRIES = 3

LINK_LOST = re.compile(
    r"Lost communication with MCU 'mcu'"
    r"|mcu 'mcu': Unable to connect"
    r"|Failed automated reset of MCU 'mcu'"
    r"|Unable to open serial port"
)


def log(msg):
    print(msg, flush=True)


def should_restart(info, tries, since_last, printer_on):
    """Restart now? info is Moonraker's printer/info, since_last the seconds
    since the last try; printer_on() is only called when everything else says yes."""
    if info.get("state") not in ("error", "shutdown"):
        return False  # "startup": Klipper is still trying by itself
    if not LINK_LOST.search(info.get("state_message", "")):
        return False
    if since_last < (RETRY_S if tries < FAST_TRIES else SLOW_RETRY_S):
        return False
    return printer_on()


def printer_info():
    with urllib.request.urlopen(MOONRAKER + "/printer/info", timeout=5) as r:
        return json.load(r)["result"]


def firmware_restart():
    req = urllib.request.Request(MOONRAKER + "/printer/firmware_restart", data=b"", method="POST")
    with urllib.request.urlopen(req, timeout=30) as r:
        r.read()


def restore_address(interface):
    """Put the host's printer-side address back if it is missing."""
    try:
        shown = subprocess.run(["ip", "-4", "-o", "addr", "show", "dev", interface],
                               capture_output=True, text=True, check=True).stdout
        if f" {HOST_ADDRESS} " in shown:
            return
        subprocess.run(["ip", "addr", "replace", HOST_ADDRESS, "dev", interface], check=True)
        log(f"put {HOST_ADDRESS} back on {interface}")
    except (OSError, subprocess.CalledProcessError) as e:
        log(f"address check on {interface} failed: {e}")


def printer_answers(interface):
    restore_address(interface)
    return subprocess.run(
        ["ping", "-c", "1", "-W", "1", PRINTER_IP],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    ).returncode == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--interface", required=True, help="Ethernet interface towards the printer")
    interface = parser.parse_args().interface
    tries = 0
    last = float("-inf")
    log("ffa3-autoconnect started")
    while True:
        time.sleep(POLL_S)
        try:
            info = printer_info()
        except Exception:
            continue  # Moonraker restarting or Klippy not connected to it yet
        if info.get("state") == "ready":
            if tries:
                log(f"Klipper ready after {tries} restart(s)")
            tries = 0
            continue
        if not should_restart(info, tries, time.monotonic() - last,
                              lambda: printer_answers(interface)):
            continue
        tries += 1
        last = time.monotonic()
        first = (info.get("state_message", "").splitlines() or [""])[0]
        log(f"printer answers, Klipper {info['state']} ({first}) -> FIRMWARE_RESTART #{tries}")
        try:
            firmware_restart()
        except Exception as e:
            log(f"firmware_restart failed: {e}")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit(0)
