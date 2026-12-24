#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Log, screen and result of the stick installer.

log() {
	echo "[$(cut -d' ' -f1 "$R/proc/uptime")] $*" >> "$LOG"
}

# run a command, with its output in the log
step() {
	local rc
	log "START $*"
	"$@" >> "$LOG" 2>&1
	rc=$?
	log "END exit=$rc"
	return $rc
}

# show NAME: put a full-screen picture on the display; failing is not fatal
show() {
	cat "$P/screens/$1.img" 2>> "$LOG" > "$R/dev/fb0" || log "screen write failed"
}

# finish RESULT SCREEN: record the result and wait for power-off
finish() {
	log "RESULT $1"
	echo "$1" > "$OUT/RESULT.txt"
	sync
	show "$2"
	sleep 100000
	exit 0
}

fail() {
	finish "FAILED: $1" stopped
}
