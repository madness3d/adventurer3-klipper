# Choosing a host

The host is the computer that runs Klipper. It sits next to the printer and has to
be on whenever you print. It needs:

- Linux: Raspberry Pi OS, Debian or Armbian
- 512 MB of memory or more
- **a cable to the printer**: a built-in Ethernet port or a USB network adapter. The
  printer's port is 100 Mbit/s, so any adapter is fast enough
- a connection to your home network, by cable or Wi-Fi

Wi-Fi between the host and the printer is not supported. Klipper needs a short and
steady delay. The printer's USB port does not work for this either: it is only for
USB sticks.

## Two ways to connect

```
A) through a router or switch               B) straight to the host

 home network                                home network
      |                                           :
  router/switch                                   : Wi-Fi
   |         |                                    :
  host     printer                              host ---- cable ---- printer
```

**A** is what we use. **B** needs no router next to the printer and suits a
Raspberry Pi Zero 2 W. Add `--direct` to the host installer in that case. We have not
tested B yet.

## Our setup (A, tested)

| Part | What we use |
|---|---|
| Host | Orange Pi Lite: four Cortex-A7 cores, 512 MB of memory, no Ethernet port of its own |
| Network | a USB network adapter on the Orange Pi |
| Connection | host and printer plugged into the same small router |
| System | Armbian, with Klipper, Moonraker and Fluidd |

Measured between this host and the printer: 1200 pings in two minutes, none lost,
0.56 ms on average and 2.7 ms at worst. The printer is ready about 30 seconds after
it is turned on.

## Raspberry Pi Zero 2 W (B, not tested yet)

The Zero 2 W has the same amount of memory as our Orange Pi and also gets its
Ethernet port from a USB adapter, so we expect it to work. If you try it, please tell
us in an issue.

You need:

- Raspberry Pi Zero 2 W and its 5 V power supply
- microSD card
- adapter from micro USB (OTG) to USB-A
- USB network adapter. Choose one that works in Linux without a separate driver
- short network cable

Steps:

1. Install [MainsailOS](https://docs.mainsail.xyz/mainsailos/), which supports the
   Zero 2 W and includes Klipper, Moonraker and Mainsail. Or install Raspberry Pi OS
   Lite and use [KIAUH](https://github.com/dw-0/kiauh). Set up Wi-Fi and SSH in
   Raspberry Pi Imager.
2. Plug the USB network adapter into the port marked **USB**, not the one marked
   **PWR IN**.
3. Do [install](install.md) steps 1 and 2, which prepare the printer.
4. Plug the network cable straight from the adapter into the printer and continue
   from step 3. In step 4 add `--direct`:
   ```bash
   sudo host/install.sh --interface eth0 --direct --replace-config
   ```

The Zero 2 W has little memory. Leave out camera streaming and other extra services,
at least until printing works.

## Other computers

| Host | Notes |
|---|---|
| Raspberry Pi 3B, 3B+, 4, 5 | Built-in Ethernet port. Use Wi-Fi for the home network and B, or a cable and A |
| Old laptop or mini PC with Debian | Works the same way. Turn off sleep mode |
| A computer that already runs Klipper for another printer | Possible with a second Klipper and Moonraker, but `host/install.sh` is made for one printer |

Only the Orange Pi has been tested by us.

If you would rather have the Raspberry Pi **inside** the printer and do not mind
soldering, see [Klippventurer](https://github.com/synthread/Klippventurer). It does
not use the printer's own touch screen.
