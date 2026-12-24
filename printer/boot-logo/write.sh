#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Writes the prepared logo blocks, then the kernel header; puts the old blocks
# back if the result does not check out. Run on the printer by
# tools/boot_logo.py, from a folder that holds its files.
# Order: the picture first, the header last. Stopped in between, the kernel's
# checksum does not match and the boot loader takes the spare kernel.

cd "$(dirname "$0")" || exit 1
. ./vars
# settable for the tests only
DEV="${BOOTLOGO_DEV:-/dev/mmcblk0}"
PROC="${BOOTLOGO_PROC:-/proc}"

md5sum -c sums || { echo "ABORT: files damaged, nothing written"; exit 1; }

# md5 of the boot area as it is on the flash, not as cached
readback() {
	sync
	echo 3 > "$PROC/sys/vm/drop_caches"
	dd if="$DEV" bs=512 count=40960 2>/dev/null | md5sum | cut -d' ' -f1
}

# put new|old
put() {
	dd if="$1_img" of="$DEV" bs=4096 seek="$SEEK" conv=notrunc,fsync 2>&1 &&
		dd if="$1_head" of="$DEV" bs=4096 seek="$HEAD" conv=notrunc,fsync 2>&1
}

[ "$(readback)" = "$MOLD" ] || { echo "ABORT: the flash is not as expected, nothing written"; exit 1; }
trap '' HUP INT TERM PIPE
put new
if [ "$(readback)" = "$MNEW" ]; then
	echo "WRITE OK"
	exit 0
fi
echo "MISMATCH, putting the old blocks back"
put old
if [ "$(readback)" = "$MOLD" ]; then
	echo "RESTORED"
	exit 2
fi
echo "RESTORE FAILED: DO NOT TURN OFF"
exit 3
