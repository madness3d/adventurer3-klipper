# SPDX-License-Identifier: AGPL-3.0-only
"""The pure part of boot_logo.py: the boot area as bytes, nothing else.

The boot area is the first 40960 sectors of the printer's eMMC. In it, at byte
0x1400, is the kernel as a legacy uImage (64-byte big-endian header). The boot
logo is a picture inside the kernel's data.
"""
import binascii
import hashlib
import re
import struct

SECTOR = 512
AREA_SECTORS = 40960
AREA_SIZE = AREA_SECTORS * SECTOR
HEADER_AT = 0x1400
HEADER_SIZE = 64
KERNEL_AT = HEADER_AT + HEADER_SIZE
MAGIC = 0x27051956
HEADER_CRC = slice(4, 8)
DATA_CRC = slice(24, 28)
# U-Boot falls back to a kernel without header here when a checksum is wrong
SPARE = slice(20490 * SECTOR, (20490 + 20460) * SECTOR)
LOGO_SIZE = 240 * 320 * 2
PAGE = 4096

# showFlashforgeLogo, one word per instruction. "?" is a hex digit that differs
# between builds; HHHH and LLLL build the address of the logo; JAL and J are
# jumps with any target.
FUNCTION = """
27bdffe0 afbf001c afb10018 afb00014 8c91???? 8c90???? 3c05???? 3c04????
3c06???? 2484???? 24a5???? JAL 24c6???? 3c03HHHH 00001021 2463LLLL
10500006 00622021 90850000 02222021 24420001 J a0850000
""".split()


class Refused(Exception):
    """A reason why nothing may be written."""


def _word_pattern(word):
    """Regex for one little-endian instruction word of FUNCTION."""
    if word == "JAL":
        return rb"...[\x0c-\x0f]"
    if word == "J":
        return rb"...[\x08-\x0b]"
    high, low = word[:4], word[4:]
    if low in ("HHHH", "LLLL"):
        return b"(?P<%s>..)" % low[:1].encode() + re.escape(bytes.fromhex(high)[::-1])
    if low == "????":
        return b".." + re.escape(bytes.fromhex(high)[::-1])
    return re.escape(bytes.fromhex(word)[::-1])


# a lookahead, so that overlapping matches are counted too
PATTERN = re.compile(b"(?=" + b"".join(map(_word_pattern, FUNCTION)) + b")", re.DOTALL)


def crc(data):
    return binascii.crc32(data) & 0xFFFFFFFF


def md5(data):
    return hashlib.md5(data).hexdigest()


def _header(area):
    return area[HEADER_AT:KERNEL_AT]


def _header_crc(header):
    return crc(header[:4] + bytes(4) + header[8:])


def _kernel(area):
    size = struct.unpack(">I", _header(area)[12:16])[0]
    return area[KERNEL_AT:KERNEL_AT + size]


def check_image(area):
    """Check the uImage; return (load address, kernel)."""
    if len(area) != AREA_SIZE:
        raise Refused(f"the boot area is {len(area)} bytes, expected {AREA_SIZE}")
    header = _header(area)
    magic, header_crc, _, size, load, _, data_crc = struct.unpack(">7I", header[:28])
    if magic != MAGIC:
        raise Refused("there is no kernel image at byte 0x1400 (wrong magic number)")
    if _header_crc(header) != header_crc:
        raise Refused("the checksum of the kernel header is wrong")
    if KERNEL_AT + size > SPARE.start:
        raise Refused(f"the kernel ({size} bytes) does not fit before the spare kernel")
    kernel = _kernel(area)
    if crc(kernel) != data_crc:
        raise Refused("the checksum of the kernel is wrong")
    return load, kernel


def find_logo(kernel, load):
    """Offset of the logo picture in the kernel, from the code that draws it."""
    found = [m for m in PATTERN.finditer(kernel) if m.start() % 4 == 0]
    if not found:
        raise Refused("the code that draws the boot logo was not found in this kernel")
    if len(found) > 1:
        raise Refused(f"the code that draws the boot logo was found {len(found)} times, expected once")
    high = struct.unpack("<H", found[0]["H"])[0]
    low = struct.unpack("<h", found[0]["L"])[0]
    address = ((high << 16) + low) & 0xFFFFFFFF
    at = address - load
    if at < 0 or at + LOGO_SIZE > len(kernel):
        raise Refused(f"the logo address 0x{address:08x} is outside the kernel")
    if at % 4:
        raise Refused(f"the logo address 0x{address:08x} is not aligned")
    start = found[0].start()
    if at < start + 4 * len(FUNCTION) and start < at + LOGO_SIZE:
        raise Refused("the logo would overlap the code that draws it")
    # the header block is written last, on its own
    if (KERNEL_AT + at) // PAGE <= HEADER_AT // PAGE:
        raise Refused("the logo shares a disk block with the kernel header")
    return at


def inspect(area):
    """All checks of a boot area; return the logo's offset in the kernel."""
    load, kernel = check_image(area)
    return find_logo(kernel, load)


def picture_of(area, at):
    return area[KERNEL_AT + at:KERNEL_AT + at + LOGO_SIZE]


def has_spare(area):
    return b"Linux version " in area[SPARE]


def with_picture(area, at, picture):
    """A copy of the area with the picture at `at` and both checksums redone."""
    if len(picture) != LOGO_SIZE:
        raise Refused(f"the picture is {len(picture)} bytes, expected {LOGO_SIZE}")
    new = bytearray(area)
    new[KERNEL_AT + at:KERNEL_AT + at + LOGO_SIZE] = picture
    header = bytearray(_header(area))
    header[DATA_CRC] = struct.pack(">I", crc(_kernel(new)))
    header[HEADER_CRC] = struct.pack(">I", _header_crc(bytes(header)))
    new[HEADER_AT:KERNEL_AT] = header
    new = bytes(new)
    assert_only_logo_and_checksums(area, new, at)
    return new


def assert_only_logo_and_checksums(old, new, at):
    allowed = [(HEADER_AT + s.start, HEADER_AT + s.stop) for s in (HEADER_CRC, DATA_CRC)]
    allowed.append((KERNEL_AT + at, KERNEL_AT + at + LOGO_SIZE))
    done = 0
    for start, stop in allowed:
        assert old[done:start] == new[done:start], "something else than the logo changed"
        done = stop
    assert len(old) == len(new) and old[done:] == new[done:], "something else than the logo changed"


def restored(current, backup):
    """The current area with the backup's picture; return (new area, offset).

    The current checksums need not be right: an interrupted write can be undone.
    """
    at = inspect(backup)
    if len(current) != AREA_SIZE:
        raise Refused("the boot area of the printer was not read completely")
    try:
        # equal apart from picture and checksums == giving it the backup's
        # picture gives the backup's header and kernel
        new = with_picture(current, at, picture_of(backup, at))
    except AssertionError:
        new = None
    end = KERNEL_AT + len(_kernel(backup))
    if new is None or new[HEADER_AT:end] != backup[HEADER_AT:end]:
        raise Refused("the backup is from another kernel than the one on the printer")
    return new, at


def write_parts(old, new, at):
    """The files write.sh needs: changed blocks, their checksums and variables."""
    first = (KERNEL_AT + at) // PAGE
    end = (KERNEL_AT + at + LOGO_SIZE + PAGE - 1) // PAGE
    header = HEADER_AT // PAGE
    files = {}
    for name, area in (("new", new), ("old", old)):
        files[f"{name}_img"] = area[first * PAGE:end * PAGE]
        files[f"{name}_head"] = area[header * PAGE:(header + 1) * PAGE]
    files["sums"] = "".join(f"{md5(data)}  {name}\n" for name, data in files.items()).encode()
    files["vars"] = f"SEEK={first}\nHEAD={header}\nMNEW={md5(new)}\nMOLD={md5(old)}\n".encode()
    return files
