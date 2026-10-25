#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
work=${LAUREL_WORKSPACE:-$(dirname -- "$repo")}
mode=DEBUG
ufs=0
extra=()
for arg in "$@"; do
  case "$arg" in
    --release) mode=RELEASE ;;
    --ufs-experiment) ufs=1 ;;
    --incremental) extra+=(--skip-rootfs-gen) ;;
    *) echo "Usage: $0 [--release] [--incremental] [--ufs-experiment]" >&2; exit 2 ;;
  esac
done
"$repo/scripts/check-deps.sh"
python3 "$repo/scripts/validate-memory-map.py"
out="$work/artifacts"
if [ "$ufs" -eq 1 ]; then out="$out/ufs-experiment"; fi
mkdir -p "$out" "$work/logs"
export LAUREL_UFS_ENABLE="$ufs"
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
python3 "$repo/scripts/validate-acpi.py" "$out/workspace/Build/laurel_sprout/${mode}_CLANG38" | tee "$out/acpi-validation.json"
echo "Build and structural validation passed. Hardware execution requires separate observation."
