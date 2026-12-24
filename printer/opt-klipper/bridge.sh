#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Klipper mode: motion MCU serial <-> TCP bridge. Started by start.sh once the
# wired address is up.
#
# /dev/ttyS1 (motion MCU, 230400) <-> TCP 10.10.100.254:5038. That address is
# on br-lan: the Ethernet port, and also the printer's own hotspot if that is
# turned on. The port has no password.
# One client at a time (the Klipper host's ffa3-mcu-bridge); socat is started
# again after each disconnect.
#
# Two ways the link can stay dead until someone kills socat by hand:
#  1. Klipper restarts (RESTART, FIRMWARE_RESTART, systemctl restart klipper):
#     the host closes its end, but socat 1.7.3 here keeps the connection in
#     CLOSE_WAIT, sleeping in poll(), and never listens again; Klipper stays in
#     "startup" with "No communication with MCU". The cause: after a plain
#     RESTART the MCU keeps sending its periodic sensor reports, and socat's
#     half-close wait restarts on each one, so neither end ever quits. Both
#     ends run with -t 0 (quit on the first EOF), which ends the link at once.
#     The watchdog stays as a backstop: it kills socat when the connection is
#     in CLOSE_WAIT on two checks 2 s apart, and the host's bridge and Klipper
#     then reconnect by themselves (ready about 6 s after the kill).
#  2. The host vanishes without closing (power cut, cable): TCP keepalive
#     (10 s idle, 3 probes 5 s apart) ends the dead connection.

R="${FFA3_ROOT:-}"
LOG="$R/tmp/klipper_bridge.log"
WIRED_IP=10.10.100.254
PORT=5038

watchdog() {
	n=0
	while true; do
		sleep 2
		if netstat -tn 2>/dev/null | grep -q "$WIRED_IP:$PORT .*CLOSE_WAIT"; then
			n=$((n + 1))
			if [ $n -eq 2 ]; then
				echo "$(date) watchdog: link in CLOSE_WAIT (host closed it) -> restarting socat" >> "$LOG"
				kill $(pidof socat) 2>/dev/null
			elif [ $n -ge 4 ]; then
				echo "$(date) watchdog: socat still in CLOSE_WAIT -> kill -9" >> "$LOG"
				kill -9 $(pidof socat) 2>/dev/null
				n=0
			fi
		else
			n=0
		fi
	done
}

echo "$(date) bridge start (watchdog + keepalive)" >> "$LOG"
watchdog &

while true; do
	socat -t 0 TCP-LISTEN:$PORT,bind=$WIRED_IP,reuseaddr,nodelay,keepalive,keepidle=10,keepintvl=5,keepcnt=3 \
		GOPEN:"$R/dev/ttyS1",raw,nonblock,echo=0,b230400 >> "$LOG" 2>&1
	echo "$(date) socat exited rc=$?" >> "$LOG"
	sleep 1
done
