# Install

You need:

- an Adventurer 3, already connected to your Wi-Fi. Ours is a Lite with stock
  firmware 1.2.5. Others are at your own risk, see
  [will it work on my printer](../README.md#will-it-work-on-my-printer)
- a USB stick of 1 GB or more, formatted as FAT32, with nothing on it
- a host with Klipper, Moonraker and Fluidd or Mainsail already installed. See
  [choosing a host](hosts.md)
- a network cable from the printer to the host, or to the same router or switch as
  the host
- an SSH key. If you do not have one: `ssh-keygen -t ed25519`

Take the network cable out of the printer until step 3 is done. The stock software
hands out network addresses on that port, which can disturb a home network. The
stick turns this off.

## 1. Make the USB stick

On a 64-bit Linux PC, or in WSL on Windows. The first command that builds something
downloads a compiler that does not run on a Raspberry Pi or a Mac:

```bash
git clone https://github.com/madness3d/adventurer3-klipper
cd adventurer3-klipper
tools/build_ui.sh
tools/make_stick.sh --key ~/.ssh/id_ed25519.pub
```

On a Mac, or if you do not want to compile the touch screen program, download `ffui`
from the [releases page](https://github.com/madness3d/adventurer3-klipper/releases)
instead of running `tools/build_ui.sh`, and give its location:

```bash
tools/make_stick.sh --key ~/.ssh/id_ed25519.pub --ui ~/Downloads/ffui
```

Use the `.pub` file: that is the public half of your key. Copy the **contents** of
`build/usb_stick/` to the stick, so that `flashforge_init.sh` is at its top level.

## 2. Run the stick

1. Turn the printer off, insert the stick and turn the printer on.
2. The screen shows **Installing**. This takes several minutes, because the stick
   first makes a full backup of the printer's Linux side.
3. **Installed**: turn the printer off, remove the stick.
   **Stopped**: turn the printer off and read `ffa3_result/log.txt` on the stick.

| Installing | Installed | Stopped |
|---|---|---|
| ![](images/stick_working.png) | ![](images/stick_done.png) | ![](images/stick_stopped.png) |

Copy the folder `ffa3_result` from the stick to a safe place. **Do not share it:**
the backup contains your Wi-Fi password and the printer's serial number.

The printer still works exactly as before. The stick added SSH and the files for
Klipper mode, but did not turn it on.

## 3. Connect the cable and log in

Turn the printer on and plug in the network cable. Give the host an address in the
printer's network. The host installer in step 4 makes this permanent.

`ip -br link` lists the host's ports: a built-in one is often `eth0` or `end0`, a USB
adapter can be `eth0` or a long name that starts with `enx`. Use that name in place
of `eth0` below.

```bash
ip -br link
sudo ip addr add 10.10.100.2/24 dev eth0
ping -c 3 10.10.100.254
ssh root@10.10.100.254 /opt/klipper/klipper-mode status
```

SSH works with the key you put on the stick. If the key is on another computer,
copy it to the host or run the `ssh` commands there, using the printer's
Wi-Fi address.

## 4. Set up the host

On the host:

```bash
git clone https://github.com/madness3d/adventurer3-klipper
cd adventurer3-klipper
sudo host/install.sh --interface eth0 --replace-config --dry-run     # only shows what it would do
sudo host/install.sh --interface eth0 --replace-config
```

`--replace-config` puts our `printer.cfg` in place of the one that came with your
Klipper installation, and keeps a backup of the old one next to it. Leave it out
only if you want to merge the two files yourself.

If the installer prints a warning about `moonraker.conf`, make the change it asks for
and restart Moonraker. Without it the touch screen cannot connect.

If the printer is plugged **straight into the host**, as with a Raspberry Pi Zero
2 W, add `--direct`. The host then uses that port only for the printer and Wi-Fi for
everything else.

## 5. Check the chip

```bash
ssh root@10.10.100.254 /opt/klipper/klipper-mode check
```

- `chip: 0x0414 - tested`: continue.
- `chip: no answer`: the firmware cannot be written with this method. Turn the
  printer off and on, and it works as before.
- Another ID: the firmware is built for an STM32F103 and may not run on your chip.
  Turning the printer off and on takes you back to normal. If you want to try
  anyway, add `--any-chip` to the last command in step 6.

If your model is not a Lite, open `printer.cfg` now and check that the pins, motor
drivers and temperature limits match your printer. The Pro needs `tmc2209` in place
of `tmc2208`.

## 6. Build and write the firmware

On the host:

```bash
host/build-mcu-firmware.sh
ssh root@10.10.100.254 'cat > /opt/klipper/klipper.bin' < build/klipper.bin
ssh root@10.10.100.254 /opt/klipper/klipper-mode on
```

The first `ssh` line copies the file. `scp` does not work with this printer.

The last command checks the chip again, writes the firmware, compares it and
restarts the printer. Do not turn the printer off while it runs.

The new touch screen appears after the restart, and Klipper connects by itself
in about half a minute. If something went wrong, see [restore](restore.md).

## 7. First checks, before any print

Stay next to the printer, with your hand near the power switch.

1. **Move > home button**: the head goes up, then to the right, and the bed moves
   to its end. Turn the power off if something pushes against its end and does not
   stop.
2. **Preheat > PLA**: both temperatures rise steadily. **Off** stops the heating.
3. Continue with [calibration](calibration.md).

## Updating Klipper later

When you update Klipper on the host, build and write the firmware again so that the
versions match:

```bash
host/build-mcu-firmware.sh
ssh root@10.10.100.254 'cat > /tmp/klipper.bin' < build/klipper.bin
ssh root@10.10.100.254 /opt/klipper/klipper-mode firmware /tmp/klipper.bin
```

## Updating the touch screen program

Download `ffui` from the
[releases page](https://github.com/madness3d/adventurer3-klipper/releases) or build it
with `tools/build_ui.sh`. The printer must not be printing.

```bash
ssh root@10.10.100.254 'cat > /opt/klipper/ffui.new' < ffui
ssh root@10.10.100.254 'cd /opt/klipper && chmod 755 ffui.new && cp ffui ffui.old && mv ffui.new ffui && sync && killall ffui'
```

The screen starts again by itself in a few seconds. Your settings stay. The old version
is kept as `/opt/klipper/ffui.old`.

## Security

- `root` can log in over SSH only with your key, not with a password.
- The motion controller's port (5038) has no password. It is open on the Ethernet
  port and on the printer's own hotspot if you have turned that on, but not on your
  Wi-Fi network. Use it only in a network you trust.
