#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
missing=0
for cmd in git python3 gcc-15 g++-15 make aarch64-linux-gnu-gcc aarch64-linux-gnu-objcopy iasl nasm dtc fdtget msgfmt gzip; do
  if ! command -v "$cmd" >/dev/null; then echo "Missing dependency: $cmd" >&2; missing=1; fi
done
for cmd in clang llvm-ar; do
  if [ ! -x "${CLANG38_BIN:-/usr/lib/llvm-21/bin/}$cmd" ]; then echo "Missing LLVM executable: $cmd" >&2; missing=1; fi
done
for path in Common/edk2/edksetup.sh Common/edk2-platforms/Readme.md GPLDrivers/Library/SimpleInit/SimpleInit.inc GPLDrivers/Library/SimpleInit/libs/freetype/include/ft2build.h; do
  if [ ! -f "$repo/$path" ]; then echo "Missing source: $path; run scripts/init-sources.sh" >&2; missing=1; fi
done
if [ "$missing" -ne 0 ]; then exit 1; fi
echo "Build dependencies available; hardware tools:"
for cmd in adb fastboot qdl edl; do command -v "$cmd" || true; done
