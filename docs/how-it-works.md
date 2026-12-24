# How it works

The Adventurer 3 Lite has two computers inside:

- a small **Linux board** (MediaTek MT7688, OpenWrt 15.05.1) that runs the touch
  screen, Wi-Fi, the Ethernet port and Flashforge's own software;
- a **motion controller** (an STM32F103-class microcontroller) that drives the
  motors, heaters and fans. The two talk over a serial port.

Klipper needs more memory than the Linux board has, so it runs on a separate
computer (the *host*, for example a Raspberry Pi). The printer's Linux board
passes the motion controller's serial port to the host over Ethernet.

```
 host (Raspberry Pi etc.)                    printer
+---------------------------+   Ethernet   +-----------------------------------+
| Klipper, Moonraker,       |              | Linux board      motion controller|
| Fluidd or Mainsail        |              |                                   |
| /run/ffa3/mcu  <- socat --+-- TCP 5038 --+-> bridge.sh -> /dev/ttyS1 -> MCU  |
| Moonraker :7125  <--------+--------------+-- ffui (touch screen)             |
| 10.10.100.2               |              | 10.10.100.254                     |
+---------------------------+              +-----------------------------------+
```

## Addresses

| What | Value | Why |
|---|---|---|
| Printer, Ethernet port | `10.10.100.254` | Flashforge's fixed address, not changed |
| Host, Ethernet port | `10.10.100.2/24` | extra address next to the host's normal one |
| Motion controller over TCP | `10.10.100.254:5038` | one connection at a time |
| Moonraker | `10.10.100.2:7125` | the touch screen talks to it |
| Klipper's serial port on the host | `/run/ffa3/mcu` | made by `ffa3-mcu-bridge.service` |

Printing over Wi-Fi is not supported: Klipper needs the short and steady delay of
a cable.

## Files on the printer

Everything this project adds is in `/opt/klipper/`:

| File | What it does |
|---|---|
| `klipper-mode` | the command you use: `status`, `check`, `on`, `off`, `firmware`, `uninstall` |
| `mcu.sh` | chip check and flashing, used by `klipper-mode` |
| `start.sh` | starts Klipper mode at power-on |
| `bridge.sh` | serial port to TCP, restarted when the link drops |
| `ffui` | the touch screen program |
| `ffui.conf` | its settings (created on first change) |
| `klipper.bin` | the motion controller firmware you built |
| `enabled` | exists = Klipper mode, missing = stock Flashforge software |

Two stock files get a small change, and the originals stay next to them:

- `/opt/auto_run.sh`: a few lines that start Klipper mode when
  `/opt/klipper/enabled` exists. Original: `/opt/auto_run.sh.stock`.
- `/etc/dnsmasq.conf`: one line that stops the printer from handing out network
  addresses on its Ethernet port. Without it, a printer plugged into your home
  network could give other devices a wrong address.
  Original: `/etc/dnsmasq.conf.stock`.

## Nozzle height: why printing is blocked at first

The Z endstop is at the top, so Klipper has to know how far it is from the bed.
That distance differs between printers and changes when the plate is replaced with
glass or PEI. A value measured on another printer can press the nozzle into the
bed.

This configuration therefore starts with `position_endstop: 148`, which is a
marker for "not measured", and `START_PRINT` refuses to run until you have
measured the real value. The measurement starts well above the bed and comes down
in steps you choose. See [calibration](calibration.md).

Two measured values, only to show the size of the difference: 151.3 mm (stock
plate, Klippventurer's printer) and 152.0 mm (glass in place of the stock plate,
our printer).

## Chip check

Flashforge has used several motion controller chips. The firmware built here is
for the STM32F103 (ID `0x0414`). `klipper-mode on` asks the chip for its ID first
and stops if it is anything else, unless you add `--any-chip`. The chip's built-in loader answers this
question; nothing is written.

## Things that must stay as they are

- `[fan] cycle_time: 0.1`: at 0.01 the fan only buzzed and did not start at 20-40 %.
- The print head fan also cools the heatbreak, so the config keeps it at 50 % or
  more while the nozzle is hot.
- The touch screen program never writes the whole screen at once while Klipper
  runs. Full-screen writes slowed the serial link enough for a `Timer too close`
  shutdown.
- GPIO 41 on the Linux board is never touched. The stock software uses it as an
  input.
