<p align="center"><img src="docs/images/logo.png" width="200" alt="A3 Klipper"></p>

# Klipper for the Flashforge Adventurer 3, with a working touch screen

Run [Klipper](https://www.klipper3d.org/) on a Flashforge Adventurer 3
**without soldering or opening the printer**, and keep using its own touch screen.
You need a USB stick, a network cable and a small computer such as a Raspberry Pi
Zero 2 W. You can go back to the stock software with one command.

![Touch screen: home, printing, print list and calibration](docs/images/screen_main.png)

> [!WARNING]
> **Beta, tested on one Adventurer 3 Lite.** It should probably also work on the
> Adventurer 3 and Adventurer 3 Pro. [Status](#status) lists what has been tested.
> This replaces the firmware of the motion controller, which controls the heaters.
> You do this at your own risk. Do not leave the printer alone until you have seen it
> heat, stop and print correctly.

This project is not made or supported by Flashforge.

## Will it work on my printer?

We made this for an **Adventurer 3 Lite** with stock firmware 1.2.5 and an STM32F103
motion chip, because that is the printer we have. It should probably also work on the
**Adventurer 3** and **Adventurer 3 Pro**, which have the same mainboard. You can try it
on any Adventurer 3: it tells you when your printer differs from ours and goes on, and
you do it at your own risk.

| | What we have | What to expect with others |
|---|---|---|
| Model | Adventurer 3 Lite | [Klippventurer](https://github.com/synthread/Klippventurer) lists the 3, 3C, Lite, Pro and several rebrands as one family with the same mainboard. The Pro has TMC2209 drivers: change every `tmc2208` in `printer.cfg` to `tmc2209` |
| Stock firmware | 1.2.5 (1.2.5-1.6-20210329) | Any version. The installer stops only if it cannot make the backup, or cannot find the line that starts Flashforge's software, because our lines go right before it. Nothing on the printer has been changed then |
| Motion chip | STM32F103, ID `0x0414` | Klippventurer reports that HK32 and GD32 work too, and that Nation N32 does not. One command shows your chip's ID before anything is written. Another ID needs `--any-chip`, and a chip that does not answer cannot be written |
| Host | Orange Pi Lite | Any small Linux computer that runs Klipper, for example a Raspberry Pi Zero 2 W with a USB network adapter. See [choosing a host](docs/hosts.md) |

If you try it on another model, please tell us in an issue how it went, also when it
worked.

## What is better than in the stock software

| | Stock software | This project |
|---|---|---|
| Part fan | On or off; a slicer's fan speed is ignored [1] | Any speed from the slicer, the screen or a browser. Never under 50 % while the nozzle is hot, because the same fan cools the hot end |
| Nozzle height | Steps of 0.1 mm. On our printer the right value fell between two steps | Steps of 0.01 mm |
| First layer | The height cannot be changed during a print | Move the nozzle up or down by 0.01 mm while it prints, and save it |
| Bed levelling | 9 points with paper, steps of 0.1 mm | 9 points with paper, steps of 0.01 mm. One point can be measured again without doing all nine |
| Changes during a print | Nozzle and bed temperature | Also fan, print speed and nozzle height |
| Print view | | Time left, layer number, printer board temperature |
| Slicers | Made for FlashPrint. Files from others have traps: a line with a comment at the end is skipped [1] | Normal Klipper G-code. OrcaSlicer profiles included |
| Pressure advance | Not supported [1] | Supported by Klipper. Not tuned yet: our tests with PLA showed no clear difference |
| Remote use | FlashPrint. One network connection at a time | Fluidd or Mainsail in any browser, Home Assistant, several at once |
| Enclosure fan | Always at full speed in our prints | Set by filament: full for PLA, off for ABS/ASA, then 10 minutes of airing |
| ABS/ASA | | 30 minutes of chamber preheating before the print |
| Network port | Hands out addresses to other devices, which can disturb a home network | Turned off |

[1] Reported by other owners:
[OrcaSlicer issue 4514](https://github.com/OrcaSlicer/OrcaSlicer/issues/4514),
[G-code notes by rmeissn](https://gist.github.com/rmeissn/f24294a20b57c870abf1c9e760e54954).
The rest is from our own printer with stock firmware 1.2.5.

We do not promise faster prints. Our drawer test went from 6 h 21 min to 4 h 16 min,
but the new one also had two walls instead of three, and most of the gain comes from
better slicer settings.

![Calibration screens](docs/images/screen_calibrate.png)

## What you lose while Klipper mode is on

- Printing from a USB stick
- FlashPrint and Flashforge's cloud
- Wi-Fi setup on the screen (set up Wi-Fi in the stock software first)
- The buzzer
- Screen languages other than English and Finnish
- Printing without the host: it has to be on all the time

## Status

| | |
|---|---|
| PLA printing, several prints of more than 4 hours | works |
| Touch screen: preheat, filament, movement, light, prints, bed mesh, Z offset | works |
| Reconnecting after a restart of Klipper or the printer | works |
| Going back to the stock software | works |
| Changing the boot logo and putting the old one back | works |
| PETG, ABS, ASA | preheating and fan settings included. The slicer profiles are for PLA |
| USB stick installer, host installer, nozzle height screen | not tested yet. Our own printer was set up by hand |
| Adventurer 3, Adventurer 3 Pro | should work, not tested |
| Raspberry Pi Zero 2 W, or any host plugged straight into the printer | should work, not tested |

## Install

1. [Choose a host](docs/hosts.md): what we use, and a parts list for a Raspberry Pi
   Zero 2 W.
2. [Install](docs/install.md): USB stick, host, firmware.
3. [Calibrate](docs/calibration.md): **printing is blocked until the nozzle height
   has been measured.** Values from another printer can press the nozzle into the
   bed.
4. Import the [OrcaSlicer profiles](orca/).
5. Optional: [change the boot logo](docs/boot-logo.md).

Going back: [restore the stock software](docs/restore.md).
Curious: [how it works](docs/how-it-works.md).

## Thanks

This project stands on the work of others:

- [Klippventurer](https://github.com/synthread/Klippventurer) by synthread and
  contributors: the pin table, driver settings and mechanics in `printer.cfg`,
  and the way to put the motion controller into its loader. Klippventurer also
  covers other Flashforge printers and has a version with a Raspberry Pi inside
  the printer.
- [ffa3_ssh_installer](https://github.com/vegardw/ffa3_ssh_installer) and the
  [Adventurer 3 reference pages](https://vegardw.github.io/flashforge-adventurer-3/)
  by vegardw: SSH from a USB stick and the idea of passing the serial port to
  another computer over the network.
- [Klipper](https://github.com/Klipper3d/klipper),
  [Moonraker](https://github.com/Arksine/moonraker) and
  [Fluidd](https://github.com/fluidd-core/fluidd).

Licences of the parts: [THIRD_PARTY.md](THIRD_PARTY.md).

## Licence

[AGPL-3.0](LICENSE), because `printer.cfg` is based on Klippventurer.
