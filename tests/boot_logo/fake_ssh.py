# SPDX-License-Identifier: AGPL-3.0-only
"""Stands in for ssh: runs the command here, with the printer's paths replaced."""
import os
import subprocess
import sys

printer = os.environ["FAKE_PRINTER"]
command = sys.argv[-1]
with open(f"{printer}/commands", "a") as log:
    log.write(command + "\n")
if os.environ.get("FAKE_DROP") and "write.sh" in command:
    sys.exit(255)
for real, fake in (("if=/dev/mmcblk0", f"if={printer}/device"),
                   (" /sys/block/", f" {printer}/sys/block/"),
                   ("d=/tmp/bootlogo", f"d={printer}/tmp/bootlogo")):
    command = command.replace(real, fake)
for real in ("=/dev/mmcblk", " /sys/", " /proc/"):
    if real in command:
        sys.exit(f"fake ssh: real path left in: {command}")
env = dict(os.environ, BOOTLOGO_DEV=f"{printer}/device", BOOTLOGO_PROC=f"{printer}/proc")
sys.exit(subprocess.run([os.environ["BUSYBOX"], "ash", "-c", command], env=env).returncode)
