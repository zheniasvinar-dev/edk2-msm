#!/usr/bin/env bash
set -euo pipefail
ROOTDIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
OUTDIR="${LAUREL_WORKSPACE:-$(dirname -- "$ROOTDIR")}/artifacts"
WORKSPACE="$OUTDIR/workspace"
DEVICE=laurel_sprout
SOC_PLATFORM=SM6125
SOC_PLATFORM_L=sm6125
VENDOR_NAME=Xiaomi
PLATFORM_NAME=laurel_sprout
_MODE=${1:-DEBUG}
TOOLCHAIN=CLANG38
EXT=
source "$ROOTDIR/configs/sm6125.conf"
source "$ROOTDIR/configs/devices/laurel_sprout.conf"
source "$ROOTDIR/Silicon/Qualcomm/sm6125/platform.sh.inc"
test -s "$WORKSPACE/Build/$DEVICE/${_MODE}_${TOOLCHAIN}/FV/SM6125_UEFI.fd" || { echo 'Build firmware first' >&2; exit 1; }
make -C "$ROOTDIR/tools/BootShim" UEFI_BASE="$FD_BASE" UEFI_SIZE="$FD_SIZE" -B
platform_build_kernel
platform_build_bootimg
python3 "$ROOTDIR/scripts/laurelctl.py" validate "$OUTDIR/boot-laurel_sprout.img"
