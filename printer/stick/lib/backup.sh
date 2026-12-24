#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copy of the printer's flash memories to the stick, made before any change.
# Reads only. A finished backup (COMPLETE) is never overwritten.

# copy_device NAME FILE BLOCKSIZE
copy_device() {
	step dd if="$R/dev/$1" of="$OUT/backup/$2" bs="$3"
}

save_state() {
	local b="$OUT/backup"
	opkg list-installed > "$b/opkg-before.txt"
	ls -la "$R/etc/rc.d" "$R/etc/init.d" "$R/root" > "$b/dirs-before.txt" 2>&1
	cp "$R/etc/passwd" "$b/passwd-before.txt"
	cp "$R/etc/group" "$b/group-before.txt"
}

checksum_backup() (
	cd "$OUT/backup" && md5sum *.bin *.img > backup.md5 && cat backup.md5
)

run_backup() {
	local n
	if [ -f "$OUT/backup/COMPLETE" ]; then
		log "backup already on the stick"
		return 0
	fi
	save_state
	for n in 0 1 2 3; do
		copy_device "mtd$n" "mtd$n.bin" 65536 || fail "backup of mtd$n failed"
	done
	for n in 0 1; do
		copy_device "mmcblk0boot$n" "mmcblk0boot$n.bin" 65536 || log "WARNING: mmcblk0boot$n not readable"
	done
	sync
	copy_device mmcblk0p1 mmcblk0p1.img 1048576 || fail "backup of the system partition failed"
	sync
	step checksum_backup || fail "backup checksum list failed"
	: > "$OUT/backup/COMPLETE" || fail "cannot write to the stick"
	sync
	log "backup done"
}
