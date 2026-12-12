#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
#
# Build the onyx (Amazon Fire HD 8 Plus, 10th generation) kernel from this
# tree: arm64 defconfig with only ARCH_MEDIATEK, the fragments in
# onyx/configs (in this order) and the device tree mt8168-amazon-onyx.dts.
# Run inside onyx/kernel-shell.nix (CROSS_COMPILE).
#
# Usage: onyx/build.sh <output dir>
# Output: <output dir>/arch/arm64/boot/Image, the modules under
#         <output dir>/modinst/lib/modules and
#         <output dir>/arch/arm64/boot/dts/mediatek/mt8168-amazon-onyx.dtb
set -euo pipefail
src=$(realpath "$(dirname "$0")/..")
out=$(realpath -m "${1:?usage: $0 <output dir>}")
mkdir -p "$out"

# LOCALVERSION= (empty, set) keeps scripts/setlocalversion from adding "+":
# the release is 6.18.33-onyx (CONFIG_LOCALVERSION).
mk() { make -C "$src" O="$out" ARCH=arm64 CROSS_COMPILE="${CROSS_COMPILE:?}" LOCALVERSION= "$@"; }

mk defconfig
others=$(grep -E '^config ARCH_' "$src/arch/arm64/Kconfig.platforms" | awk '{print $2}' | grep -vx ARCH_MEDIATEK)
args=()
for a in $others; do args+=(--disable "$a"); done
"$src/scripts/config" --file "$out/.config" "${args[@]}"
# onyx-6.18-trim.config drops wireless, netfilter and xHCI, which the later
# fragments add back as modules.
fragments=()
for f in bringup trim android vcodec camera netd; do
	fragments+=("$src/onyx/configs/onyx-6.18-$f.config")
done
"$src/scripts/kconfig/merge_config.sh" -m -O "$out" "$out/.config" "${fragments[@]}"
mk olddefconfig

while IFS= read -r line; do
	case "$line" in
	CONFIG_*=n) grep -qx "# ${line%=n} is not set" "$out/.config" || echo "WARN: $line not applied" ;;
	CONFIG_*) grep -qx "$line" "$out/.config" || echo "WARN: $line not applied" ;;
	esac
done < <(cat "${fragments[@]}")

mk -j"$(nproc)" Image.gz modules dtbs
rm -rf "$out/modinst"
mk INSTALL_MOD_PATH="$out/modinst" INSTALL_MOD_STRIP=1 modules_install >/dev/null
ls -l "$out/arch/arm64/boot/Image" "$out/arch/arm64/boot/dts/mediatek/mt8168-amazon-onyx.dtb"
