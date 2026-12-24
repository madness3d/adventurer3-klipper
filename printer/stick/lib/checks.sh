#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Everything that must be true before anything on the printer is changed.
# Any model and firmware version may try; only what cannot work stops here.

# The tested combination: this model with this md5 of Flashforge's
# /opt/auto_run.sh. FFA3_STOCK_MD5 is for the tests only.
TESTED_MODEL=Adventurer3-Lite
STOCK_MD5="${FFA3_STOCK_MD5:-f721968e22fab9a617893ff05f4f37ac}"
# free space the backup needs on the stick, KiB
NEED_KIB=700000
# the line of auto_run.sh that starts the stock software: Lite, Adventurer 3
START_LINE='^(/opt/finder_rush/exe/finder-rush-mips|/opt/PROGRAM/ffstartup-mipsle)'

md5_of() {
	md5sum "$1" 2>/dev/null | cut -d' ' -f1
}

check_manifest() {
	local want rel bad=0 count=0
	while read -r want rel; do
		[ -n "$want" ] || continue
		count=$((count + 1))
		if [ "$(md5_of "$P/$rel")" != "$want" ]; then
			log "md5 MISMATCH: $rel"
			bad=1
		fi
	done < "$P/MANIFEST.md5"
	[ $bad = 0 ] && [ $count -gt 0 ]
}

has_ssh_key() {
	grep -Eq '^(ssh-ed25519|ssh-rsa|ecdsa-sha2-nistp256) AAAA' "$P/authorized_keys"
}

already_patched() {
	grep -q /opt/klipper/enabled "$R/opt/auto_run.sh" && [ -f "$R/opt/auto_run.sh.stock" ]
}

# there must be a known place for our lines
check_boot_script() {
	already_patched && return 0
	[ "$(grep -Ec "$START_LINE" "$R/opt/auto_run.sh")" = 1 ] && return 0
	log "last lines of /opt/auto_run.sh:"
	tail -n 15 "$R/opt/auto_run.sh" >> "$LOG" 2>&1
	return 1
}

# note_model MODEL: sets RESULT_OK, warns when the combination is not tested
note_model() {
	local original="$R/opt/auto_run.sh" md5
	already_patched && original="$original.stock"
	md5=$(md5_of "$original")
	RESULT_OK=OK
	[ "$1" = "$TESTED_MODEL" ] && [ "$md5" = "$STOCK_MD5" ] && return 0
	RESULT_OK="OK (not tested: $1)"
	log "model $1, auto_run.sh md5 $md5: not tested, continuing"
}

enough_space() {
	local free
	# counted from the end: df may wrap a long device name onto its own line
	free=$(df -k "$STICK" | awk 'END{print $(NF-2)}')
	log "free on stick: ${free} KiB"
	[ "${free:-0}" -ge $NEED_KIB ]
}

# run_checks MODEL
run_checks() {
	note_model "$1"
	check_manifest || fail "files on the stick are damaged or missing"
	has_ssh_key || fail "ffa3/authorized_keys has no SSH public key"
	check_boot_script || fail "no single start line of the stock software in /opt/auto_run.sh: open an issue and attach log.txt"
	[ -f "$P/opt-klipper/ffui" ] || fail "the touch screen program ffui is missing from the stick"
	[ -f "$OUT/backup/COMPLETE" ] || enough_space || fail "the stick needs $NEED_KIB KiB free"
	log "checks OK"
}
