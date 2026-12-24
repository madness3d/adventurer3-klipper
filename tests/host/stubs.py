# SPDX-License-Identifier: AGPL-3.0-only
"""A temp root and fake system commands for the shell script tests."""
import os
import shutil
import stat
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REAL_TOOLS = ("bash", "basename", "cat", "chmod", "cp", "cut", "date", "dirname", "grep",
              "install", "mkdir", "mktemp", "mv", "nproc", "rm", "sed", "stat", "touch")


class ScriptCase(unittest.TestCase):
    """PATH holds only the stubs and a few real file tools."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="ffa3-test-")
        self.addCleanup(shutil.rmtree, self.tmp)
        self.bin = os.path.join(self.tmp, "bin")
        os.mkdir(self.bin)
        self.calls_file = os.path.join(self.tmp, "calls")
        for tool in REAL_TOOLS:
            os.symlink(shutil.which(tool), os.path.join(self.bin, tool))

    def stub(self, name, body="exit 0"):
        path = os.path.join(self.bin, name)
        with open(path, "w") as f:
            f.write(f'#!/usr/bin/env -S bash\necho "{name} $*" >>"{self.calls_file}"\n{body}\n')
        os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)
        if not os.path.exists(os.path.join(self.bin, "env")):
            os.symlink(shutil.which("env"), os.path.join(self.bin, "env"))

    def script(self, path, *args, **env):
        return subprocess.run(
            ["bash", os.path.join(REPO, path), *args], capture_output=True, text=True,
            timeout=30, env={"PATH": self.bin, "HOME": self.tmp, **env})

    def calls(self, prefix=""):
        if not os.path.exists(self.calls_file):
            return []
        with open(self.calls_file) as f:
            return [line for line in f.read().splitlines() if line.startswith(prefix)]

    def write(self, path, text=""):
        full = os.path.join(self.tmp, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "w") as f:
            f.write(text)
        return full

    def read(self, path):
        with open(os.path.join(self.tmp, path)) as f:
            return f.read()
