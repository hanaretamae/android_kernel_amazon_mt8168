#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
#
# Build the MediaTek connectivity modules (Wi-Fi, Bluetooth) of onyx out of
# tree, against a build of this kernel (onyx/build.sh), from
# onyx/mtk_connectivity_module (see onyx/README.md for what it holds).
# Run inside onyx/kernel-shell.nix.
#
# Usage: onyx/build-conn.sh <kernel output dir> <work dir>
# Output: the modules under <work dir>/mtk_connectivity_module, and the
#         four that the vendor loads under <work dir>/vendor-modules
#         (without debug information).
set -euo pipefail
ksrc=$(realpath "$(dirname "$0")/..")
kout=$(realpath "${1:?usage: $0 <kernel output dir> <work dir>}")
work=$(realpath -m "${2:?usage: $0 <kernel output dir> <work dir>}")
src=$work/mtk_connectivity_module
rm -rf "$src"
mkdir -p "$work"
cp -a "$ksrc/onyx/mtk_connectivity_module" "$src"

export LOCALVERSION=""
make -C "$ksrc" O="$kout" ARCH=arm64 CROSS_COMPILE="${CROSS_COMPILE:?}" \
    M="$src" CONN_SRC="$src" MTK_HDR="$src/onyx-mtk-hdr" \
    MTK_PLATFORM=mt8168 CONFIG_MTK_PLATFORM=\"mt8168\" CONFIG_MTK_COMBO=m \
    CONFIG_MTK_COMBO_CHIP=\"CONSYS_8168\" CONFIG_MTK_COMBO_CHIP_CONSYS_8168=y \
    CONFIG_MTK_COMBO_BT=m CONFIG_MTK_COMBO_WIFI=m CONFIG_MTK_BTIF=m \
    KCFLAGS="-Wno-error=format -Wno-error=empty-body -Wno-error=misleading-indentation -Wno-error=old-style-declaration -Wno-error=enum-int-mismatch -Wno-error=unused-function -Wno-error=attribute-warning -Wno-error=unused-variable" \
    TARGET_BUILD_VARIANT=userdebug -j"$(nproc)" modules

for m in onyx-plat/onyx_conn_plat onyx-btif/btif_drv onyx-connadp/connadp \
         common/wmt_drv wlan/adaptor/wmt_chrdev_wifi \
         wlan/core/gen4m/wlan_drv_gen4m bt/mt66xx/wmt/bt_drv; do
    sha256sum "$src/$m.ko"
done
rm -rf "$work/vendor-modules"
mkdir -p "$work/vendor-modules"
for m in common/wmt_drv wlan/adaptor/wmt_chrdev_wifi wlan/core/gen4m/wlan_drv_gen4m \
         bt/mt66xx/wmt/bt_drv; do
    "${CROSS_COMPILE}strip" --strip-debug -o "$work/vendor-modules/${m##*/}.ko" "$src/$m.ko"
done
sha256sum "$work"/vendor-modules/*.ko
