# Back to the stock software

## Normal way

```bash
ssh root@10.10.100.254 /opt/klipper/klipper-mode off
```

The printer restarts with Flashforge's software. It notices the unknown motion
controller firmware and shows **"firmware update failed, press ok to repair"**.
Press **OK**: it writes the stock firmware back from the printer's own storage.
We have done this on our printer.

To use Klipper again: `/opt/klipper/klipper-mode on`.

## Remove the changes to the stock files too

```bash
ssh root@10.10.100.254 /opt/klipper/klipper-mode uninstall
```

This also puts back the original start script and network setting. SSH stays on; the
command tells you how to remove it.

On the host: `sudo host/install.sh --uninstall`.

If you changed the boot logo, [put the old one back](boot-logo.md#3-put-the-old-logo-back)
separately, before you remove SSH.

## When something does not work

| Problem | What to do |
|---|---|
| Writing the firmware failed | Turn the printer off and on. The stock screen offers "repair": press OK |
| The screen says it is connecting and nothing happens | Check the cable and that the host is on. On the host: `ping 10.10.100.254` and `systemctl status ffa3-mcu-bridge` |
| No answer on the Ethernet port | Wait two minutes. If the printer cannot start its network in Klipper mode, it turns Klipper mode off by itself and restarts with the stock software |
| Klipper: "Lost communication with MCU" | Happens when the printer is turned off. It reconnects by itself after the printer is on again |
| Klipper stops because of a heater or temperature | Do **not** just restart it. Read the message and check the printer first |
| "Nozzle height not measured yet" | See [calibration](calibration.md) |

If the repair button does not help, or your printer has no stock motion firmware
stored in it, install Flashforge's own update package from a USB stick. That writes
both the software and the motion controller firmware. Klippventurer has
[instructions and links](https://github.com/synthread/Klippventurer/blob/main/docs/uninstall-soldered.md)
for this. We have not needed it ourselves.

The full backup of the printer's Linux side is on your USB stick in
`ffa3_result/backup/`. It is there for emergencies; there is no automatic way to
write it back.
