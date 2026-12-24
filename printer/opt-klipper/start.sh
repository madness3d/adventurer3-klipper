#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Klipper mode start. Run by /opt/auto_run.sh instead of the Flashforge UI
# (finder-rush-mips or
# ffstartup-mipsle) when /opt/klipper/enabled exists.
#
# Bridges the motion MCU serial port /dev/ttyS1 to TCP 5038 (bridge.sh). The
# address 10.10.100.254 is on br-lan: that is the Ethernet port and also the
# printer's own hotspot if that is turned on. The port has no password.
#
# Baud: 230400 is a standard Linux rate (the MT7688 runs it at 227273,
# divisor 11 from 2.5 MHz); the Klipper MCU firmware is built for 230400.
# GPIO41 is never touched (the stock software uses it as an IRQ input).

R="${FFA3_ROOT:-}"
LOG="$R/tmp/klipper_bridge.log"
WIRED_IP=10.10.100.254
. "$R/opt/klipper/mcu.sh"

echo "$(date) klipper mode start" >> "$LOG"

# MCU runs from its own flash (BOOT0 low) and is powered (GPIO19 high).
gp 39 0
gp 19 1

# Touch UI: draws on the screen and talks to Moonraker on the host over the
# wired link; it shows "connecting" until the network and Klipper are up.
# Restarted if it exits. Without the binary: the logo stays.
if [ -x "$R/opt/klipper/ffui" ]; then
	( while true; do
		"$R/opt/klipper/ffui" >> "$R/tmp/ffui.log" 2>&1
		echo "$(date) ffui exited rc=$?" >> "$R/tmp/ffui.log"
		sleep 2
	done ) &
fi

# Flashforge disabled the network autostart (/etc/rc.d has K90network but no
# S20network); finder-rush-mips runs "/etc/init.d/network restart" itself.
# Without it neither WiFi (apcli0) nor the wired br-lan comes up. It also
# runs "wifi reload_legacy" for the MediaTek WiFi driver.
# In the background: the restart takes ~8 s, most of it the WiFi driver init
# and ra0 joining br-lan, which the wired bridge does not need. The wired
# address is up ~1.5 s in, so the bridge starts ~6 s sooner.
( "$R/etc/init.d/network" restart >> "$LOG" 2>&1
  echo "$(date) network restart done" >> "$LOG" ) &

# Wait for the wired address (br-lan, static, force_link) before binding.
# Safety net: if the network does not come up in 90 s, go back to the stock
# UI (which starts the network itself) so the printer stays reachable.
i=0
while ! ifconfig br-lan 2>/dev/null | grep -q "inet addr:$WIRED_IP"; do
	i=$((i+1))
	if [ $i -gt 90 ]; then
		echo "$(date) no br-lan address after 90 s -> stock UI, reboot" >> "$LOG"
		cp "$LOG" "$R/opt/klipper/last_failed_start.log" 2>/dev/null
		mv "$R/opt/klipper/enabled" "$R/opt/klipper/enabled.off"
		sync
		reboot
		exit 1
	fi
	sleep 1
done
echo "$(date) br-lan up after ${i} s" >> "$LOG"

# The bridge with its link watchdog and TCP keepalive.
exec /bin/sh "$R/opt/klipper/bridge.sh"
