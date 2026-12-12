#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
#
# Make the kernel blob of an onyx boot image from the android17-6.18 build
# (onyx/build.sh): onyx/shim followed by the 6.18 Image
# (padded to 16 bytes), gzip'd, with the onyx DTB appended, as with the stock
# kernel. LK loads it at 0x40080000 like the stock kernel, and the shim moves
# the Image to the 2 MiB boundary that a 6.18 Image needs
# (Documentation/arch/arm64/booting.rst). Needs CROSS_COMPILE
# (onyx/kernel-shell.nix) and, for the smaller output, zopfli.
#
# Usage: onyx/make-kernel-blob.sh <kernel output dir> <out blob>
set -euo pipefail
kout=$(realpath "$1"); out=$(realpath -m "$2")
here=$(dirname "$(realpath "$0")")
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

payload_off=0x1000
image=$kout/arch/arm64/boot/Image
cp "$image" "$work/Image"
truncate -s %16 "$work/Image"
payload_size=$(stat -c %s "$work/Image")
kimage_size=$(python3 -c 'import struct,sys; print(struct.unpack("<Q", open(sys.argv[1],"rb").read(24)[16:24])[0])' "$image")
"${CROSS_COMPILE:?}gcc" -nostdlib -static -Wl,-Ttext=0 -Wl,--build-id=none \
	-DPAYLOAD_OFF=$payload_off -DPAYLOAD_SIZE=$payload_size \
	-DIMAGE_SIZE=$(( payload_off + kimage_size )) \
	-o "$work/shim.elf" "$here/shim/shim.S"
"${CROSS_COMPILE}objcopy" -O binary "$work/shim.elf" "$work/shim.bin"
[ "$(stat -c %s "$work/shim.bin")" -le $((payload_off)) ]
truncate -s $((payload_off)) "$work/shim.bin"
# zopfli, as the earlier trial images on the build host (*.zopfli.gz):
# gzip -9 made 0x5ab8d9 bytes of the test 390 kernel, over the LK limit
# below; zopfli 0x5746f3.
if command -v zopfli > /dev/null; then
	cat "$work/shim.bin" "$work/Image" > "$work/kernel.raw"
	zopfli --i15 -c "$work/kernel.raw" > "$work/kernel.gz"
else
	echo "WARNING: no zopfli; gzip -9 makes a larger kernel" >&2
	cat "$work/shim.bin" "$work/Image" | gzip -9n > "$work/kernel.gz"
fi
cat "$work/kernel.gz" "$kout/arch/arm64/boot/dts/mediatek/mt8168-amazon-onyx.dtb" > "$out"

# The stock LK stopped before loading the kernel whenever this blob was
# 0x5845d3 bytes or larger, and loaded every one up to 0x5822e5 (the stock
# 4.14 blob is larger, so it is not a plain limit; docs/PORTING_PLAN.md,
# 2026-11-14, tests 6, 7, 14 and 15). Warn above the largest known good size.
kernel_sz=$(stat -c %s "$out")
if [ "$kernel_sz" -gt $((0x5822e5)) ]; then
	printf 'WARNING: kernel blob is 0x%x bytes, larger than 0x5822e5, the largest the stock LK is known to load\n' "$kernel_sz" >&2
fi
