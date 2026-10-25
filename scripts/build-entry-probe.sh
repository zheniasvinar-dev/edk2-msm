#!/usr/bin/env bash
set -euo pipefail
ROOTDIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
work=${LAUREL_WORKSPACE:-$(dirname -- "$ROOTDIR")}
OUTDIR="$work/artifacts/entry-probe"
WORKSPACE="$work/artifacts/workspace"
DEVICE=laurel_sprout
_MODE=DEBUG
TOOLCHAIN=CLANG38
EXT=
source "$ROOTDIR/configs/sm6125.conf"
source "$ROOTDIR/configs/devices/laurel_sprout.conf"
source "$ROOTDIR/Silicon/Qualcomm/sm6125/platform.sh.inc"
mkdir -p "$OUTDIR"
test -s "$WORKSPACE/Build/$DEVICE/${_MODE}_${TOOLCHAIN}/FV/SM6125_UEFI.fd"
make -C "$ROOTDIR/tools/BootShim" -B UEFI_BASE="$FD_BASE" UEFI_SIZE="$FD_SIZE" EXTRA_CFLAGS=-DLAUREL_ENTRY_PROBE=1
platform_build_kernel
platform_build_bootimg
python3 "$ROOTDIR/scripts/laurelctl.py" validate "$OUTDIR/boot-laurel_sprout.img" > "$OUTDIR/validation.json"
(cd "$OUTDIR" && sha256sum boot-laurel_sprout.img >SHA256SUMS)
# Restore ordinary generated shims for subsequent normal builds.
make -C "$ROOTDIR/tools/BootShim" -B UEFI_BASE="$FD_BASE" UEFI_SIZE="$FD_SIZE"
echo "ENTRY PROBE ONLY: clear scanout, white top band, then request Fastboot. Does not run UEFI."
