# Build environment for android17-6.18 on onyx (onyx/build.sh).
# Usage: nix-shell onyx/kernel-shell.nix --run "onyx/build.sh <out>"
{ pkgs ? import <nixpkgs> { } }:

let
  cross = pkgs.pkgsCross.aarch64-multiplatform;
in
pkgs.mkShell {
  nativeBuildInputs = with pkgs; [
    gcc
    gnumake
    flex
    bison
    bc
    perl
    python3
    openssl
    elfutils
    pkg-config
    cpio
    gzip
    dtc
    # The boot image kernel blob (onyx/make-kernel-blob.sh): gzip -9
    # makes it larger than the stock LK loads.
    zopfli
    cross.buildPackages.gcc
  ];
  CROSS_COMPILE = "aarch64-unknown-linux-gnu-";
  ARCH = "arm64";
}
