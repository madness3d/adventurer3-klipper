# SPDX-License-Identifier: AGPL-3.0-only
"""The touch screen program without its screen (driver.c), steered from a test against a fake Moonraker."""
import atexit
import functools
import os
import subprocess
import tempfile
import unittest

from fake_moonraker import FakeMoonraker

HERE = os.path.dirname(os.path.abspath(__file__))
UI = os.path.join(HERE, "..", "..", "ui")


@functools.lru_cache(maxsize=None)
def driver():
    """Compiles driver.c, once per test run; any warning is an error."""
    tmp = tempfile.TemporaryDirectory()
    atexit.register(tmp.cleanup)
    exe = os.path.join(tmp.name, "driver")
    subprocess.run(["gcc", "-std=gnu99", "-O1", "-Wall", "-Wextra", "-Werror", "-I", UI, os.path.join(HERE, "driver.c"),
                    "-o", exe], check=True)
    return exe


class Ui(unittest.TestCase):
    """Each test has a working directory of its own; the driver's settings files are there."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = tmp.name
        self.mr = FakeMoonraker()
        self.addCleanup(self.mr.close)
        self.p = None
        self.addCleanup(self.stop)

    def start(self):
        self.p = subprocess.Popen([driver(), str(self.mr.port)], cwd=self.dir, stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, text=True)

    def stop(self):
        if self.p:
            self.p.stdin.close()
            self.p.wait(timeout=10)
            self.p.stdout.close()
            self.p = None

    def cmd(self, line):
        """One command; the driver starts with the first one."""
        if not self.p:
            self.start()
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
