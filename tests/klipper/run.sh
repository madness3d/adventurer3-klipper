#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# Loads host/config/printer.cfg in the real Klipper in batch mode and checks the macros.
set -euo pipefail
[ $# -ge 2 ] || { echo "usage: $0 KLIPPER_DIR MCU_DICT [PYTHON]" >&2; exit 2; }
exec "${3:-python3}" "$(dirname "$0")/check.py" "$1" "$2" -v
