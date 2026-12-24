# SPDX-License-Identifier: AGPL-3.0-only
"""Render the touch screen's states on a PC: compiles preview.c with the local gcc and makes PNGs.

    python3 ui/preview.py [-o DIR]    all states, themes and languages as PNG
    python3 ui/preview.py --readme    also writes the README images to docs/images
"""
import argparse
import os
import subprocess
import sys
import tempfile

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
from fbshot import H, W, rgb565_image  # noqa: E402

README = {  # file: (theme, four states), language English
    "screen_main.png": ("dark", ["a1_home", "c1_printing", "b1_print_list", "e1_cal_menu"]),
    "screen_calibrate.png": ("dark", ["i4_ztop_adjust", "g2_mesh_probe", "g3_mesh_done", "f3_zcal_adjust"]),
    "screen_light.png": ("light", ["a1_home", "j1_heat", "j2_filament", "j3_move"]),
}
SCALE, GAP, BACK = 2, 16, (0x26, 0x26, 0x2B)


def render(outdir):
    """Compile and run preview.c; the raw frames go to outdir. Any compiler warning is an error."""
    exe = os.path.join(outdir, "preview")
    cmd = ["gcc", "-std=gnu99", "-O1", "-Wall", "-Wextra", "-Werror", os.path.join(HERE, "preview.c"), "-o", exe]
    subprocess.run(cmd, check=True)
    subprocess.run([exe, outdir], check=True, stdout=subprocess.DEVNULL)
    return sorted(f[:-4] for f in os.listdir(outdir) if f.endswith(".raw"))


def load(outdir, name):
    with open(os.path.join(outdir, name + ".raw"), "rb") as f:
        return rgb565_image(f.read())


def side_by_side(images):
    """The screens in one row, scaled, with gaps between them."""
    w, h = W * SCALE, H * SCALE
    sheet = Image.new("RGB", (len(images) * (w + GAP) - GAP, h), BACK)
    for i, img in enumerate(images):
        sheet.paste(img.resize((w, h), Image.Resampling.NEAREST), (i * (w + GAP), 0))
    return sheet


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("-o", "--out", help="folder for the PNGs (default: a new temporary one)")
    ap.add_argument("--readme", action="store_true", help="write the README images to docs/images")
    args = ap.parse_args()
    out = args.out or tempfile.mkdtemp(prefix="ffui-preview-")
    os.makedirs(out, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        names = render(tmp)
        for name in names:
            load(tmp, name).save(os.path.join(out, name + ".png"))
        if args.readme:
            docs = os.path.join(ROOT, "docs", "images")
            os.makedirs(docs, exist_ok=True)
            for file, (theme, states) in README.items():
                side_by_side([load(tmp, f"{s}_{theme}_en") for s in states]).save(os.path.join(docs, file), optimize=True)
                print(os.path.join(docs, file))
    print(f"{len(names)} screens in {out}")


if __name__ == "__main__":
    main()
