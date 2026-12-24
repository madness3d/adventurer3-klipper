#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Motion controller access (the firmware is built for STM32F103, ID 0x0414) through its ROM bootloader on /dev/ttyS1
# (stm32flash 0.4, 57600 8E1). Sourced by klipper-mode and start.sh.
#
# GPIO19 = MCU power/reset, GPIO39 = BOOT0.
# GPIO41 is never touched: the stock software uses it as an interrupt input.

R="${FFA3_ROOT:-}"

# gp PIN VALUE: drive one GPIO output
gp() {
	[ -d "$R/sys/class/gpio/gpio$1" ] || echo "$1" > "$R/sys/class/gpio/export"
	echo out > "$R/sys/class/gpio/gpio$1/direction"
	echo "$2" > "$R/sys/class/gpio/gpio$1/value"
}

# kill -9 what survived a normal kill; fails if it still runs after that
mcu_stop_left() {
	pidof "$1" > /dev/null || return 0
	killall -9 "$1" 2>/dev/null
	sleep 1
	! pidof "$1" > /dev/null
}

# proc_pids ENTRY PATH: PIDs whose /proc/PID/ENTRY (a glob) links to PATH (a glob)
proc_pids() {
	local link pid
	for link in "$R"/proc/[0-9]*/$1; do
		case "$(readlink "$link" 2>/dev/null)" in
			$2) pid=${link#"$R"/proc/}; echo "${pid%%/*}" ;;
		esac
	done
}

# every program of the stock software, Lite and Adventurer 3
stock_pids() {
	proc_pids exe '/opt/finder_rush/*'
	proc_pids exe '/opt/PROGRAM/*'
}

stop_stock_left() {
	local left
	left=$(stock_pids)
	[ -n "$left" ] || return 0
	kill -9 $left 2>/dev/null
	sleep 1
	[ -z "$(stock_pids)" ]
}

# Stop everything that uses /dev/ttyS1. bridge.sh goes first (start.sh execs it,
# so its process is named after bridge.sh, and so is its watchdog): otherwise it
# starts socat again while the chip is being flashed. start.sh's other children
# and the touch screen (ffui) keep running. Fails if any process, whatever its
# name, still holds the port.
mcu_free_port() {
	local p
	for p in $(ps | grep '[k]lipper/bridge.sh' | awk '{print $1}'); do
		kill "$p" 2>/dev/null
	done
	killall socat 2>/dev/null
	killall finder-rush-mips 2>/dev/null
	for p in $(stock_pids); do
		kill "$p" 2>/dev/null
	done
	sleep 1
	mcu_stop_left socat && mcu_stop_left finder-rush-mips && stop_stock_left &&
		[ -z "$(proc_pids 'fd/*' /dev/ttyS1)" ]
}

# BOOT0 high, then power-cycle: the chip starts its ROM bootloader
mcu_enter_loader() {
	gp 39 1; sleep 1; gp 19 0; sleep 1; gp 19 1; sleep 1
}

# BOOT0 low, then power-cycle: the chip runs its flash again
mcu_leave_loader() {
	gp 39 0; sleep 1; gp 19 0; sleep 1; gp 19 1
}

# Print the chip ID (such as 0x0414). Only identifies, writes nothing.
# Returns 0: stm32flash knows the chip; 2: it answered but stm32flash cannot
# handle it, so it cannot be written; 1: no answer.
mcu_probe() {
	local out id
	mcu_enter_loader
	out=$(stm32flash "$R/dev/ttyS1" 2>&1)
	mcu_leave_loader
	id=$(printf '%s\n' "$out" | awk '$1 == "Device" && $2 == "ID" {print $4; exit}')
	if [ -n "$id" ]; then
		echo "$id"
		return 0
	fi
	id=$(printf '%s\n' "$out" | sed -n 's/.*unsupported device (Device ID: \(0x[0-9a-fA-F]*\)).*/\1/p')
	[ -n "$id" ] || return 1
	echo "$id"
	return 2
}

# mcu_write FILE: write and verify; returns stm32flash's exit code
mcu_write() {
	local rc
	mcu_enter_loader
	stm32flash -w "$1" -v "$R/dev/ttyS1"
	rc=$?
	mcu_leave_loader
	return $rc
}
