#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# Builds the motion controller firmware from your own Klipper checkout, so that the
# versions match. Does not touch that checkout's .config or out/.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
KLIPPER="$HOME/klipper"
OUT_FILE=build/klipper.bin
MIN_SIZE=10000 MAX_SIZE=262144
REQUIRED=(CONFIG_MACH_STM32F103=y CONFIG_STM32_CLOCK_REF_12M=y CONFIG_STM32_SERIAL_USART1=y
          CONFIG_SERIAL_BAUD=230400 CONFIG_FLASH_APPLICATION_ADDRESS=0x8000000)

die() { echo "error: $*" >&2; exit 1; }

while [ $# -gt 0 ]; do
    case "$1" in
        --klipper) [ $# -ge 2 ] || die "--klipper needs a folder"; KLIPPER=$2; shift ;;
        --out) [ $# -ge 2 ] || die "--out needs a file name"; OUT_FILE=$2; shift ;;
        -h|--help) echo "usage: host/build-mcu-firmware.sh [--klipper ~/klipper] [--out build/klipper.bin]"; exit 0 ;;
        *) die "unknown option $1" ;;
    esac
    shift
done

[ -f "$KLIPPER/Makefile" ] && [ -f "$KLIPPER/src/Kconfig" ] || die "no Klipper checkout at $KLIPPER (use --klipper)"
command -v arm-none-eabi-gcc >/dev/null || die "arm-none-eabi-gcc is missing. Install it with:
  sudo apt-get install gcc-arm-none-eabi binutils-arm-none-eabi libnewlib-arm-none-eabi"

mkdir -p "$(dirname "$OUT_FILE")"
OUT_FILE=$(cd "$(dirname "$OUT_FILE")" && pwd)/$(basename "$OUT_FILE")
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
cp "$HERE/mcu-firmware.config" "$TMP/config"

export PYTHONDONTWRITEBYTECODE=1
build() { make -C "$KLIPPER" KCONFIG_CONFIG="$TMP/config" OUT="$TMP/out/" "$@"; }
build olddefconfig
build -j"$(nproc)"

for line in "${REQUIRED[@]}"; do
    grep -qx "$line" "$TMP/config" || die "this Klipper did not keep the setting $line"
done
size=$(stat -c %s "$TMP/out/klipper.bin")
[ "$size" -ge $MIN_SIZE ] && [ "$size" -le $MAX_SIZE ] || die "klipper.bin has an unlikely size: $size bytes"
cp "$TMP/out/klipper.bin" "$OUT_FILE"

echo
echo "Built $OUT_FILE ($size bytes). Now, with the printer connected:"
echo "  scp $OUT_FILE root@10.10.100.254:/opt/klipper/klipper.bin"
echo "  ssh root@10.10.100.254 /opt/klipper/klipper-mode on"
echo "(If scp says sftp-server is not found, add -O after scp.)"
