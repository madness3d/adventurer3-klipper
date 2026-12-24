#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# Builds the contents of the installation USB stick (Linux, macOS, WSL).
#
#   tools/make_stick.sh --key ~/.ssh/id_ed25519.pub [--ui build/ffui] [--out build/usb_stick]
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
UI="$ROOT/build/ffui"
OUT="$ROOT/build/usb_stick"
CACHE="$ROOT/build/packages"
KEY=

die() {
	echo "make_stick.sh: $*" >&2
	exit 1
}

usage() {
	echo "usage: tools/make_stick.sh [--key KEY.pub] [--ui FILE] [--out DIR]" >&2
	exit 2
}

while [ $# -gt 0 ]; do
	[ $# -ge 2 ] || usage
	case "$1" in
		--key) KEY=$2 ;;
		--ui) UI=$2 ;;
		--out) OUT=$2 ;;
		*) usage ;;
	esac
	shift 2
done

md5_of() {
	if command -v md5sum >/dev/null; then md5sum "$1" | cut -d' ' -f1; else md5 -q "$1"; fi
}

sha256_of() {
	if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1
}

if [ -n "$KEY" ]; then
	[ -f "$KEY" ] || die "key file $KEY not found"
	if head -n 1 "$KEY" | grep -q 'PRIVATE KEY'; then
		die "$KEY is a PRIVATE key. Give the public one (the file ending in .pub)."
	fi
fi
[ -f "$UI" ] || die "$UI not found: run tools/build_ui.sh first"

# fetch_package SHA256 NAME URL: download into the cache, keep only if it matches
fetch_package() {
	local sha=$1 file="$CACHE/$2" url=$3
	[ -f "$file" ] && [ "$(sha256_of "$file")" = "$sha" ] && return 0
	echo "downloading $2"
	curl -fsSL --retry 2 -o "$file.part" "$url" || die "download failed: $url"
	[ "$(sha256_of "$file.part")" = "$sha" ] || die "checksum mismatch: $2"
	mv "$file.part" "$file"
}

mkdir -p "$CACHE"
while read -r sha name url; do
	[ -n "$sha" ] && fetch_package "$sha" "$name" "$url"
done < "$ROOT/printer/stick/packages.txt"

# keys filled in by hand survive a rebuild without --key
OLD_KEYS=
[ -f "$OUT/ffa3/authorized_keys" ] && OLD_KEYS=$(cat "$OUT/ffa3/authorized_keys")

F="$OUT/ffa3"
rm -rf "$F"
mkdir -p "$F/lib" "$F/opt-klipper" "$F/packages" "$F/screens"
cp "$ROOT/printer/stick/flashforge_init.sh" "$OUT/"
cp "$ROOT"/printer/stick/lib/*.sh "$F/lib/"
for f in klipper-mode mcu.sh start.sh bridge.sh; do
	cp "$ROOT/printer/opt-klipper/$f" "$F/opt-klipper/"
done
cp "$UI" "$F/opt-klipper/ffui"
while read -r sha name url; do
	[ -n "$sha" ] && cp "$CACHE/$name" "$F/packages/"
done < "$ROOT/printer/stick/packages.txt"
for s in working done stopped; do
	cp "$ROOT/printer/stick/screens/$s.img" "$F/screens/"
done

if [ -n "$KEY" ]; then
	cp "$KEY" "$F/authorized_keys"
elif [ -n "$OLD_KEYS" ]; then
	printf '%s\n' "$OLD_KEYS" > "$F/authorized_keys"
else
	echo "# Put your SSH public key (the line from your .pub file) below this line." > "$F/authorized_keys"
fi

(
	cd "$F"
	find . -type f ! -name MANIFEST.md5 ! -name authorized_keys | sed 's|^\./||' | LC_ALL=C sort |
		while read -r rel; do
			echo "$(md5_of "$rel")  $rel"
		done > MANIFEST.md5
)

echo
echo "Done: $OUT"
echo "Copy the CONTENTS of that folder to the root of an empty FAT32 USB stick (1 GB or more)."
if ! grep -Eq '^(ssh-ed25519|ssh-rsa|ecdsa-sha2-nistp256) AAAA' "$F/authorized_keys"; then
	echo "IMPORTANT: fill ffa3/authorized_keys with your SSH public key, or the installer stops."
fi
