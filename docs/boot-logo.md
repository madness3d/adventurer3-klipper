# Change the boot logo (optional)

<img src="../printer/boot-logo/a3.png" width="160" alt="A3 Klipper boot logo">

This replaces the picture the printer shows right after you turn it on, with the one
above or with your own. Nothing else needs it: skip this page if you do not mind
Flashforge's logo.

> [!WARNING]
> The logo is inside the printer's Linux kernel, so this tool writes to the kernel.
> We have done it, and put the old logo back, on one Adventurer 3 Lite. If it goes
> wrong, the printer may not start, and we know no easy way to repair that. You do
> this at your own risk.

You need SSH to the printer (steps 1 to 3 of [install](install.md)) and Python 3 on
the computer that has the key. We have used it with Klipper mode on. It should work
with Klipper mode off too, because the kernel is the same.

## 1. Look first

```bash
tools/boot_logo.py --check
```

This changes nothing. It reads the kernel of **your** printer and looks for the code
that draws the logo. If it does not find exactly one, or a checksum is wrong, it says
`Refused` and why. Then the logo of that printer cannot be changed with this tool.

Over Wi-Fi, add the printer's address: `--printer ADDRESS`. If your key is not in the
usual place, add `--key FILE`.

## 2. Change it

The printer must not be printing. Do not turn it off before the tool has finished.

```bash
tools/boot_logo.py
```

It saves a backup in `~/adventurer3-backup`, asks you to type `yes`, writes, and reads
everything back. When it says `Done`, restart the printer. Keep the backup: you need
it to get the old logo back.

If it says `DO NOT TURN THE PRINTER OFF`, leave the printer on and put the backup back
as shown in step 3.

### Your own picture

```bash
tools/boot_logo.py --picture my-logo.png
```

The picture must be a PNG or JPG of exactly 240 x 320 pixels, upright. This needs
Pillow (`pip install pillow`, or `sudo apt install python3-pil`).

## 3. Put the old logo back

```bash
tools/boot_logo.py --restore ~/adventurer3-backup/boot-DATE_TIME.bin
```

Use the oldest backup if you have changed the logo more than once.
`klipper-mode off` and `klipper-mode uninstall` do not change the logo.

## How it is kept safe

- Only the picture and the kernel's two checksums change. The size stays the same.
- The picture is written first and the checksums last. If the power goes out in
  between, the checksum does not match, and the boot loader should then start a spare
  kernel from another place in the memory. Our printer has one, and `--check` tells if
  yours does. **We have not tried whether the spare one starts.**
- The writing runs on the printer itself, so a lost connection does not stop it.
- If the result is not what it should be, the tool puts the old blocks back at once.
