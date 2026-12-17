# onyx: Amazon Fire HD 8 Plus (10th generation)

Kernel for LineageOS 24 on `onyx` (MediaTek MT8168). This branch is
android17-6.18 (`33175eca42d7`, imported as one commit without its history),
followed by one commit per onyx change, the device tree, and this directory.
Later commits move the base to a newer android17-6.18 with the same onyx
changes on top: now `24766e06c83f` (6.18.39).

## Contents

- `configs/`: config fragments, merged in this order on top of arm64
  `defconfig` with only `ARCH_MEDIATEK`: `bringup`, `trim`, `android`,
  `vcodec`, `camera`, `netd`. The release is `6.18.39-onyx`.
- `build.sh`: builds the Image, the modules and the device tree.
- `kernel-shell.nix`: the build environment (`nix-shell onyx/kernel-shell.nix`).
- `make-kernel-blob.sh`, `shim/shim.S`: the kernel blob of the boot image.
  The stock bootloader loads the kernel at 0x40080000, as for an old arm64
  Image; the shim moves the Image to the 2 MiB boundary that a 6.18 Image
  needs. The DTB is appended.
- `mtk_connectivity_module/`: source of the Wi-Fi and Bluetooth modules.
  It is https://github.com/rsuntk-oss/mtk_connectivity_module at
  `e9f4339b10371940f8cbfa5b8322428618daf175`, with:
  - the onyx changes for the 4.14 kernel and for 6.18,
  - `onyx-btif/` and `onyx-connadp/common/`: the BTIF driver and the
    connectivity adapter from Amazon's 4.14 kernel source
    (`drivers/misc/mediatek/btif/common`, `drivers/misc/mediatek/connectivity/common`;
    branch `kernel` of this repository), built here as modules,
  - `onyx-mtk-hdr/`: the headers of `drivers/misc/mediatek` of that kernel,
    which those sources include,
  - `onyx-plat/`, `onyx-compat/`: new code (MT6357 PMIC and EMI MPU services,
    6.18 compatibility headers).
- `build-conn.sh`: builds those modules against a build of this kernel.

## Build

```sh
nix-shell onyx/kernel-shell.nix --run 'onyx/build.sh ../out && onyx/build-conn.sh ../out ../conn'
nix-shell onyx/kernel-shell.nix --run 'onyx/make-kernel-blob.sh ../out ../kernel'
```

The boot image, the ramdisk and the update package are built in the
LineageOS 24 tree with the device tree (android_device_amazon_onyx, branch
`lineage-24`).

Comments in the patches and fragments refer to tests and documents of the
development repository, which is not public.
