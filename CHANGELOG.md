# Changelog

## 0.1.1-beta (2026-12-24)

- Touch screen program 0.8: knows the 240 °C and the 265 °C nozzle. It reads the stock
  software's setting, warns above the limit of your nozzle, and the limit can be changed
  under More > Nozzle limit
- Instructions for printers with a 240 °C nozzle, which need another `max_temp`
- Fixed: the install instructions used `scp`, which does not work with this printer
- Optional tool that changes the boot logo and puts the old one back

To update the touch screen program on a printer that already runs Klipper mode, see
[updating the touch screen](docs/install.md#updating-the-touch-screen-program).

## 0.1.0-beta (2026-12-24)

First public version.

- USB stick that backs up the printer and installs SSH and Klipper mode
- `klipper-mode` command: chip check, firmware writing, back to stock
- Touch screen program 0.7 with the nozzle height measurement
- Host installer, reconnecting services and Klipper configuration
- OrcaSlicer profiles for PLA
