# SPDX-License-Identifier: AGPL-3.0-only
"""A made-up boot area: a small kernel with the logo code and a made-up picture."""
import struct
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools"))
import boot_logo_image as image  # noqa: E402

LOAD = 0x80000000
CODE_AT, LOGO_AT, KERNEL_SIZE = 0x1000, 0x2F000, 0x60000
PICTURE = bytes([0x11, 0x22]) * (image.LOGO_SIZE // 2)
OTHER = bytes([0x33, 0x44]) * (image.LOGO_SIZE // 2)


def code(address=LOAD + LOGO_AT):
    """The instructions that load `address` and copy the logo."""
    low = address & 0xFFFF
    high = ((address - (low - 0x10000 if low & 0x8000 else low)) >> 16) & 0xFFFF
    words = []
    for word in image.FUNCTION:
        word = {"JAL": "0c001234", "J": "08001234"}.get(word, word)
        word = word.replace("HHHH", f"{high:04x}").replace("LLLL", f"{low:04x}").replace("????", "1234")
        words.append(int(word, 16))
    return struct.pack(f"<{len(words)}I", *words)


def kernel(address=LOAD + LOGO_AT, copies=1, filler=b"\x5a", code_at=CODE_AT, logo_at=LOGO_AT):
    data = bytearray(filler * KERNEL_SIZE)
    data[logo_at:logo_at + image.LOGO_SIZE] = PICTURE
    for n in range(copies):
        at = code_at + n * 0x400
        data[at:at + len(code(address))] = code(address)
    return bytes(data)


def area(data=None, magic=image.MAGIC, spare=True):
    data = kernel() if data is None else data
    header = bytearray(struct.pack(">7I4B32s", magic, 0, 0, len(data), LOAD, LOAD,
                                   image.crc(data), 5, 5, 2, 1, b"fake"))
    header[4:8] = struct.pack(">I", image.crc(bytes(header)))
    out = bytearray(image.AREA_SIZE)
    out[image.HEADER_AT:image.KERNEL_AT] = header
    out[image.KERNEL_AT:image.KERNEL_AT + len(data)] = data
    if spare:
        out[image.SPARE.start + 64:image.SPARE.start + 83] = b"Linux version 0.0.0"
    return bytes(out)
