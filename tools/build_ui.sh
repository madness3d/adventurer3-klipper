#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
# Build the touch screen program for the printer: ui/ffui.c -> build/ffui (MIPS, uClibc, stripped).
# Needs Linux x86_64, curl and bzip2. The first run downloads the OpenWrt SDK into the cache folder.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
cache=${XDG_CACHE_HOME:-$HOME/.cache}/adventurer3-klipper
name=OpenWrt-SDK-15.05.1-ramips-mt7688_gcc-4.8-linaro_uClibc-0.9.33.2.Linux-x86_64
url=https://archive.openwrt.org/chaos_calmer/15.05.1/ramips/mt7688/$name.tar.bz2
sha256=cb17b175c0dacada541d41928dd28bc2a6d3ebdfedd85f5e37ed3d13ef3a512a

if [ "$(uname -s) $(uname -m)" != "Linux x86_64" ]; then
	echo "The OpenWrt SDK runs on Linux x86_64 only." >&2
	exit 1
fi

mkdir -p "$cache"
tarball=$cache/$name.tar.bz2
if [ ! -f "$tarball" ]; then
	echo "Downloading the OpenWrt SDK..."
	curl -fL --retry 3 -o "$tarball.part" "$url"
	mv "$tarball.part" "$tarball"
fi
if ! echo "$sha256  $tarball" | sha256sum -c --quiet -; then
	rm -f "$tarball"
	echo "The SDK download does not match its checksum; it was removed. Run again." >&2
	exit 1
fi

sdk=$cache/$name
if [ ! -d "$sdk" ]; then
	echo "Unpacking the SDK..."
	# into a folder of its own first: a half unpacked SDK must not look complete
	tmp=$(mktemp -d "$cache/unpack.XXXXXX")
	trap 'rm -rf "$tmp"' EXIT
	tar -xjf "$tarball" -C "$tmp"
	mv "$tmp/$name" "$sdk"
fi

export STAGING_DIR=$sdk/staging_dir
gcc=$STAGING_DIR/toolchain-mipsel_24kec+dsp_gcc-4.8-linaro_uClibc-0.9.33.2/bin/mipsel-openwrt-linux-uclibc-gcc
target=$STAGING_DIR/target-mipsel_24kec+dsp_uClibc-0.9.33.2/usr

mkdir -p "$root/build"
"$gcc" -Os -pipe -mno-branch-likely -mips32r2 -mtune=24kec -mdsp -msoft-float -std=gnu99 -Wall -Wextra -s \
	-I"$target/include" -L"$target/lib" "$root/ui/ffui.c" -o "$root/build/ffui"
echo "Built $root/build/ffui ($(stat -c %s "$root/build/ffui") bytes)"
