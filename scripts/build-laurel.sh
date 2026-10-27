#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
work=${LAUREL_WORKSPACE:-$(dirname -- "$repo")}
mode=DEBUG
ufs=0
diagnostic=0
linux_probe=0
gui=0
usb=0
native_ufs=0
extra=()
for arg in "$@"; do
  case "$arg" in
    --release) mode=RELEASE ;;
    --ufs-experiment) ufs=1 ;;
    --boot-diagnostic) diagnostic=1 ;;
    --boot-trace) diagnostic=2; ufs=1 ;;
    --linux-probe) linux_probe=1; ufs=1 ;;
    --gui) gui=1; ufs=1 ;;
    --native-ufs-experiment) gui=1; ufs=1; native_ufs=1 ;;
    --usb-experiment) gui=1; ufs=1; usb=1 ;;
    --incremental) extra+=(--skip-rootfs-gen) ;;
    *) echo "Usage: $0 [--release] [--incremental] [--ufs-experiment] [--boot-diagnostic | --boot-trace | --linux-probe | --gui | --usb-experiment | --native-ufs-experiment]" >&2; exit 2 ;;
  esac
done
if [ "$diagnostic" -ne 0 ] && [ "$linux_probe" -eq 1 ]; then
  echo "Windows handoff diagnostics and Linux boot are separate test modes." >&2; exit 2
fi
if [ "$gui" -eq 1 ] && { [ "$diagnostic" -ne 0 ] || [ "$linux_probe" -eq 1 ]; }; then
  echo "The interactive menu is separate from automatic boot probes." >&2; exit 2
fi
"$repo/scripts/check-deps.sh"
python3 "$repo/scripts/validate-memory-map.py"
out="$work/artifacts"
if [ "$ufs" -eq 1 ]; then out="$out/ufs-experiment"; fi
if [ "$diagnostic" -eq 1 ]; then out="$work/artifacts/boot-diagnostic"; fi
if [ "$diagnostic" -eq 2 ]; then out="$work/artifacts/boot-trace"; fi
if [ "$linux_probe" -eq 1 ]; then out="$work/artifacts/linux-probe"; fi
if [ "$gui" -eq 1 ]; then out="$work/artifacts/gui"; fi
if [ "$usb" -eq 1 ]; then out="$work/artifacts/usb-experiment"; fi
if [ "$native_ufs" -eq 1 ]; then out="$work/artifacts/native-ufs-experiment"; fi
mkdir -p "$out" "$work/logs"
export LAUREL_UFS_ENABLE="$ufs"
export LAUREL_BOOT_DIAGNOSTIC="$diagnostic"
export LAUREL_LINUX_BOOT="$linux_probe"
export LAUREL_GUI_BOOT="$gui"
export LAUREL_USB_ENABLE="$usb"
export LAUREL_NATIVE_UFS_ENABLE="$native_ufs"
export BUILD_CC="$repo/scripts/host-cc"
export BUILD_CXX=${HOST_CXX_COMPILER:-g++-15}
export CLANG38_BIN=${CLANG38_BIN:-/usr/lib/llvm-21/bin/}
export ENABLE_LINUX_UTILS=0
export PYTHONWARNINGS=ignore::SyntaxWarning
unset CC CXX
stamp=$(date -u +%Y%m%dT%H%M%SZ)
log="$work/logs/build-$stamp.txt"
bash "$repo/build.sh" --device laurel_sprout --release "$mode" --outputdir "$out" "${extra[@]}" 2>&1 | tee "$log"
firmware="$out/workspace/Build/laurel_sprout/${mode}_CLANG38/FV/SM6125_UEFI.fd"
cp -- "$firmware" "$out/SM6125_UEFI.fd"
python3 "$repo/scripts/laurelctl.py" validate "$out/boot-laurel_sprout.img" | tee "$out/validation.json"
(cd -- "$out" && sha256sum SM6125_UEFI.fd boot-laurel_sprout.img > SHA256SUMS)
acpi_options=()
if [ "$usb" -eq 1 ]; then acpi_options+=(--expect-usb); fi
if [ "$native_ufs" -eq 1 ]; then acpi_options+=(--expect-native-ufs); fi
python3 "$repo/scripts/validate-acpi.py" "$out/workspace/Build/laurel_sprout/${mode}_CLANG38" "${acpi_options[@]}" | tee "$out/acpi-validation.json"
echo "Build and structural validation passed. Hardware execution requires separate observation."
