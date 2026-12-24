# SPDX-License-Identifier: AGPL-3.0-only
"""Screenshot of the printer screen: raw /dev/fb0 (RGB565 LE, panel rotated 180) -> PNG.

    ssh root@PRINTER 'cat /dev/fb0' | python3 fbshot.py shot.png [scale]
"""
import sys

from PIL import Image

W, H = 240, 320


def rgb565_image(raw, rotated=False):
    """A W x H RGB565 LE frame as an image; rotated: stored turned 180 degrees, as /dev/fb0 is."""
    px = []
    for i in range(W * H):
        v = raw[2 * i] | raw[2 * i + 1] << 8
        r, g, b = v >> 11, (v >> 5) & 63, v & 31
        px.append((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))
    if rotated:
        px.reverse()
    img = Image.new("RGB", (W, H))
    img.putdata(px)
    return img


def main():
    raw = sys.stdin.buffer.read()[: W * H * 2]
    if len(raw) != W * H * 2:
        sys.exit(f"expected {W * H * 2} bytes, got {len(raw)}")
    k = int(sys.argv[2]) if len(sys.argv) > 2 else 2
    rgb565_image(raw, rotated=True).resize((W * k, H * k), Image.Resampling.NEAREST).save(sys.argv[1])


if __name__ == "__main__":
    main()
