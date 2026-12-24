#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# USB stick installer. Flashforge's boot script mounts the stick at /mnt and
# runs: flashforge_init.sh MODEL PID (tested: Adventurer3-Lite 000D)
# Order: checks (nothing changed yet), backup to the stick, packages, SSH,
# DHCP, program files, and last the boot script, so that an interrupted install
# leaves a printer that boots normally.
# At the end it waits, so that the normal boot does not continue: the user
# turns the printer off and removes the stick.
PATH="${PATH:+$PATH:}/usr/sbin:/usr/bin:/sbin:/bin"
export PATH

R="${FFA3_ROOT:-}"
STICK=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
[ -n "$STICK" ] || STICK="$R/mnt"
P="$STICK/ffa3"
OUT="$STICK/ffa3_result"
LOG="$OUT/log.txt"
mkdir -p "$OUT/backup" || exit 1

for lib in report checks backup install; do
	. "$P/lib/$lib.sh" || exit 1
done

log "BEGIN args: $* stick=$STICK"
echo RUNNING > "$OUT/RESULT.txt"
sync
show working

run_checks "$1"
run_backup
install_packages
install_ssh
install_dhcp
install_programs
install_boot_script

finish "$RESULT_OK" done
