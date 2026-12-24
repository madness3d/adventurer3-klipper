# Other people's work in this project

## In this repository

| Part | From | Licence |
|---|---|---|
| Pins, driver settings and mechanics in `host/config/printer.cfg` | [Klippventurer](https://github.com/synthread/Klippventurer) | AGPL-3.0 |
| `ui/fonts/Inter-*.ttf`, and the glyphs made from them in `ui/fonts.h` | [Inter](https://github.com/rsms/inter) | SIL OFL 1.1, `ui/fonts/Inter-LICENSE.txt` |
| `ui/fonts/lucide*`, and the icons made from it in `ui/fonts.h` | [Lucide](https://github.com/lucide-icons/lucide) | ISC, `ui/fonts/lucide-LICENSE.txt` |

## Downloaded when you build

| Part | From | Licence |
|---|---|---|
| OpenSSH, OpenSSL, socat and stm32flash packages for the printer | [OpenWrt 15.05.1 archive](https://archive.openwrt.org/chaos_calmer/15.05.1/ramips/mt7688/) | each package's own; sources in the [OpenWrt packages feed](https://github.com/openwrt/packages) |
| OpenWrt SDK, used to compile the touch screen program | same archive | GPL-2.0 and others |
| Motion controller firmware, built from your own Klipper copy | [Klipper](https://github.com/Klipper3d/klipper) | GPL-3.0 |

## Ideas and documentation

[ffa3_ssh_installer](https://github.com/vegardw/ffa3_ssh_installer) (MIT) and its
[reference pages](https://vegardw.github.io/flashforge-adventurer-3/) showed the
way to SSH and to passing the serial port over the network. The scripts here are
our own.

## Not included

Flashforge's software, firmware and start scripts are not in this repository. The
installer changes the start script on your own printer and keeps the original next
to it. Flashforge and Adventurer are names of their owner and are used here only to
say which printer this is for.
