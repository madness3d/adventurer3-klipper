#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Replace the printer's boot logo (the picture shown right after power-on).

    tools/boot_logo.py [--picture FILE]     our logo, or your own picture
    tools/boot_logo.py --check              only look, change nothing
    tools/boot_logo.py --restore BACKUP.bin put the picture of a backup back

Runs on your computer and uses ssh as root. A picture is a .img file (240x320
RGB565 as the screen wants it) or, with Pillow installed, a 240x320 PNG or JPG.
"""
import argparse
import datetime
import io
import os
import subprocess
import sys
import tarfile
from pathlib import Path

import boot_logo_image as image
from boot_logo_image import Refused

FILES = Path(__file__).resolve().parents[1] / "printer" / "boot-logo"
DEFAULT_BACKUPS = "~/adventurer3-backup"

# exit codes
OK, CANCELLED, REFUSED, WRITE_FAILED, FLASH_DAMAGED = 0, 1, 3, 4, 5


class Printer:
    def __init__(self, host, key=None):
        self.host = host
        self.ssh = ["ssh", "-o", "ConnectTimeout=10"] + (["-i", key] if key else []) + [f"root@{host}"]

    def run(self, command, data=None):
        stdin = {"input": data} if data is not None else {"stdin": subprocess.DEVNULL}
        try:
            return subprocess.run(self.ssh + [command], stdout=subprocess.PIPE, **stdin)
        except OSError as error:
            raise Refused(f"cannot run ssh: {error}")

    def output(self, command, what, data=None):
        done = self.run(command, data)
        if done.returncode:
            raise Refused(f"could not {what} (ssh to {self.host} failed or the command did)")
        return done.stdout

    def check_partitions(self):
        """No partition may begin inside the area that holds the kernels."""
        out = self.output("cat /sys/block/mmcblk0/mmcblk0p*/start", "read the partition table")
        starts = [int(word) for word in out.split() if word.isdigit()]
        if not starts:
            raise Refused("could not read where the first partition starts")
        if min(starts) < image.AREA_SECTORS:
            raise Refused(f"a partition starts at sector {min(starts)}, inside the boot area")

    def read_area(self):
        print("Reading the boot area (20 MB) ...", flush=True)
        area = self.output(f"dd if=/dev/mmcblk0 bs={image.SECTOR} count={image.AREA_SECTORS} 2>/dev/null",
                           "read the flash")
        if len(area) != image.AREA_SIZE:
            raise Refused(f"only {len(area)} of {image.AREA_SIZE} bytes of the flash were read")
        return area

    def send(self, files):
        """Put the files in a new folder under /tmp; return its path."""
        out = self.output('d=/tmp/bootlogo.$$; mkdir -m 700 "$d" && echo "$d"', "make a folder on the printer")
        folder = out.decode().strip()
        self.output(f"tar -C {folder} -xf -", "copy the files to the printer", tar_of(files))
        return folder

    def write(self, folder):
        """Run write.sh so that a dropped connection cannot stop it."""
        return self.run(f"cd {folder} && {{ ( trap '' HUP INT TERM PIPE; exec sh write.sh ) "
                        "< /dev/null > log 2>&1 & wait $!; rc=$?; cat log; exit $rc; }")


def tar_of(files):
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for name, data in files.items():
            info = tarfile.TarInfo(name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
    return buffer.getvalue()


def rgb565_rotated(picture):
    """A Pillow image as the framebuffer wants it: rotated 180, RGB565 LE."""
    raw = picture.convert("RGB").rotate(180).tobytes()
    out = bytearray()
    for i in range(0, len(raw), 3):
        r, g, b = ((v * top + 127) // 255 for v, top in zip(raw[i:i + 3], (31, 63, 31)))
        out += (r << 11 | g << 5 | b).to_bytes(2, "little")
    return bytes(out)


def convert_picture(path):
    try:
        from PIL import Image
    except ImportError:
        raise Refused("PNG and JPG need Pillow (pip install pillow); or give a .img file")
    try:
        with Image.open(path) as picture:
            if picture.size != (240, 320):
                raise Refused(f"{path} is {picture.width}x{picture.height}, it must be exactly 240x320")
            return rgb565_rotated(picture)
    except OSError as error:
        raise Refused(f"cannot read the picture {path}: {error}")


def read_file(path, what):
    try:
        return Path(path).read_bytes()
    except OSError as error:
        raise Refused(f"cannot read the {what} {path}: {error.strerror}")


def load_picture(path):
    suffix = Path(path).suffix.lower()
    if suffix in (".png", ".jpg", ".jpeg"):
        return convert_picture(path)
    if suffix != ".img":
        raise Refused(f"{path}: the picture must be a .img, .png or .jpg file")
    data = read_file(path, "picture")
    if len(data) != image.LOGO_SIZE:
        raise Refused(f"{path} is {len(data)} bytes, a .img must be exactly {image.LOGO_SIZE}")
    return data


def new_backup_file(folder):
    """Open a new file named after the time; never an existing one."""
    stamp = datetime.datetime.now().strftime("%Y-%m-%d_%H%M%S")
    number = 0
    while True:
        path = folder / f"boot-{stamp}{f'-{number}' if number else ''}.bin"
        try:
            return path, os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        except FileExistsError:
            number += 1


def save_backup(area, directory):
    folder = Path(directory or DEFAULT_BACKUPS).expanduser()
    try:
        is_new = not folder.exists()
        folder.mkdir(mode=0o700, parents=True, exist_ok=True)
        if is_new or not directory:
            folder.chmod(0o700)
        path, handle = new_backup_file(folder)
        with os.fdopen(handle, "wb") as file:
            file.write(area)
            file.flush()
            os.fsync(file.fileno())
        if path.read_bytes() != area:
            raise Refused(f"the backup {path} does not read back correctly")
    except OSError as error:
        raise Refused(f"cannot save the backup in {folder}: {error.strerror}")
    return path


def report_spare(area):
    if image.has_spare(area):
        print("Spare kernel: found.")
    else:
        print("Warning: no spare kernel found. If the write is interrupted or goes wrong,\n"
              "the printer may not start at all.")


def confirmed(printer, area, backup, assume_yes):
    fallback = ("If it does lose power, it should start from its spare kernel, which nobody has tried."
                if image.has_spare(area) else
                "If it does lose power, it may not start at all.")
    print(f"\nThis writes a new boot picture into the flash memory of {printer.host}.\n"
          "Only the picture and two checksums of the kernel change.\n"
          f"A backup of the current boot area is in {backup}\n"
          "The printer must not be printing, and it must stay powered until this has finished.\n"
          f"{fallback}")
    if assume_yes:
        return True
    try:
        return input('Type "yes" to write: ').strip() == "yes"
    except EOFError:
        return False


def write_area(printer, old, new, at):
    """Write the difference between old and new; return the exit code."""
    files = image.write_parts(old, new, at)
    files["write.sh"] = read_file(FILES / "write.sh", "write script")
    folder = printer.send(files)
    print("Writing ...", flush=True)
    done = printer.write(folder)
    log = done.stdout.decode(errors="replace")
    if done.returncode == 1 and "ABORT" in log:
        print(log.strip().splitlines()[-1])
        print("Nothing was changed.")
        return REFUSED
    if done.returncode == 2 and "RESTORED" in log:
        print("The write did not check out. The old picture was put back; the flash is as before.")
        return WRITE_FAILED
    if done.returncode == 3 and "RESTORE FAILED" in log:
        print(log.strip())
        print("DO NOT TURN THE PRINTER OFF. The write failed and the old blocks could not be put back.\n"
              f"Run this tool again with --restore and your backup. The files are in {folder} on the printer.")
        return FLASH_DAMAGED
    if done.returncode != 0 or "WRITE OK" not in log:
        print("The connection was lost or the write script did not answer. It goes on by itself:\n"
              "keep the printer on, wait a minute, then run this tool with --check.")
        return WRITE_FAILED
    try:
        verified = printer.read_area() == new
        printer.run(f"rm -rf {folder}")
    except Refused:
        print("The printer reported a good write, but it could not be read back.\n"
              "Keep it on and run this tool with --check.")
        return WRITE_FAILED
    if not verified:
        print("DO NOT TURN THE PRINTER OFF. The flash does not read back as written.\n"
              "Run this tool again with --restore and your backup.")
        return FLASH_DAMAGED
    print("Done: written and read back. Restart the printer to see it.")
    return OK


def run(args, printer):
    # everything that can be wrong on this computer comes before the printer
    picture = backup = None
    if args.restore:
        backup = read_file(args.restore, "backup")
        image.inspect(backup)
    elif not args.check:
        picture = load_picture(args.picture or FILES / "a3.img")
    printer.check_partitions()
    area = printer.read_area()
    if args.restore:
        new, at = image.restored(area, backup)
    else:
        at = image.inspect(area)
    report_spare(area)
    if args.check:
        print(f"The boot logo of this printer can be replaced (found at 0x{at:x} in the kernel).\n"
              "Nothing was changed.")
        return OK
    if not args.restore:
        new = image.with_picture(area, at, picture)
    if new == area:
        print("The printer already has this picture. Nothing to do.")
        return OK
    saved = save_backup(area, args.backup_dir)
    if not confirmed(printer, area, saved, args.yes):
        print("Cancelled. Nothing was changed.")
        return CANCELLED
    return write_area(printer, area, new, at)


def parse_arguments(argv):
    parser = argparse.ArgumentParser(description="Replace the printer's boot logo.")
    parser.add_argument("--printer", default="10.10.100.254", help="address (default %(default)s)")
    parser.add_argument("--key", help="ssh private key file")
    parser.add_argument("--backup-dir", help=f"where backups go (default {DEFAULT_BACKUPS})")
    parser.add_argument("--yes", action="store_true", help="do not ask before writing")
    what = parser.add_mutually_exclusive_group()
    what.add_argument("--picture", help="240x320 .img, .png or .jpg (default: our logo)")
    what.add_argument("--restore", metavar="BACKUP.bin", help="put the picture of a backup back")
    what.add_argument("--check", action="store_true", help="only tell whether the logo can be replaced")
    return parser.parse_args(argv)


def main(argv=None):
    args = parse_arguments(argv)
    try:
        return run(args, Printer(args.printer, args.key))
    except Refused as reason:
        print(f"Refused: {reason}. Nothing was changed.")
        return REFUSED


if __name__ == "__main__":
    sys.exit(main())
