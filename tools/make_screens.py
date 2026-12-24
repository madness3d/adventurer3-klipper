#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Draw the installer's screens: raw /dev/fb0 images and PNG previews.

The panel is 240x320, RGB565 little-endian, stored rotated 180 degrees.
"""
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
W, H, MARGIN = 240, 320, 14
BG = "#0a0c14"
SCREENS = {
    "working": ("Installing", "#5aa9ff",
                "Do not turn the printer off. This takes several minutes."),
    "done": ("Installed", "#4fd18b",
             "Turn the printer off, remove the USB stick and turn it on again."),
    "stopped": ("Stopped", "#ff8a65",
                "Nothing more will be changed. Turn the printer off and read "
                "ffa3_result/log.txt on the stick."),
}


def font(weight, size):
    return ImageFont.truetype(str(ROOT / "ui" / "fonts" / f"Inter-{weight}.ttf"), size)


def wrap(text, face, width):
    lines = [""]
    for word in text.split():
        trial = f"{lines[-1]} {word}".strip()
        if face.getlength(trial) <= width:
            lines[-1] = trial
        else:
            lines.append(word)
    assert all(face.getlength(line) <= width for line in lines), text
    return lines


def draw_screen(title, colour, body):
    img = Image.new("RGB", (W, H), BG)
    d = ImageDraw.Draw(img)
    title_face, body_face = font("Bold", 30), font("Medium", 17)
    lines = wrap(body, body_face, W - 2 * MARGIN)
    step = 25
    y = (H - (60 + step * len(lines))) // 2
    d.text((W // 2, y), title, font=title_face, fill=colour, anchor="ma")
    d.rectangle((W // 2 - 20, y + 44, W // 2 + 19, y + 46), fill=colour)
    for i, line in enumerate(lines):
        d.text((W // 2, y + 62 + i * step), line, font=body_face, fill="#e8eaf2", anchor="ma")
    return img


def to_framebuffer(img):
    out = bytearray()
    rotated = img.transpose(Image.Transpose.ROTATE_180).convert("RGB").tobytes()
    for i in range(0, len(rotated), 3):
        r, g, b = rotated[i:i + 3]
        out += ((r >> 3) << 11 | (g >> 2) << 5 | b >> 3).to_bytes(2, "little")
    return bytes(out)


def main():
    raw_dir = ROOT / "printer" / "stick" / "screens"
    png_dir = ROOT / "docs" / "images"
    raw_dir.mkdir(parents=True, exist_ok=True)
    png_dir.mkdir(parents=True, exist_ok=True)
    for name, spec in SCREENS.items():
        img = draw_screen(*spec)
        (raw_dir / f"{name}.img").write_bytes(to_framebuffer(img))
        img.save(png_dir / f"stick_{name}.png")


if __name__ == "__main__":
    main()
