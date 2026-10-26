#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd -- "$repo"
git submodule update --init --depth 1 Common/edk2 Common/edk2-platforms Platform/EFI_Binaries
# The tested allocator fix is local, not yet published upstream. Seed its
# exact objects from the delivered bundle before the normal submodule checkout.
simple=GPLDrivers/Library/SimpleInit
target=$(git rev-parse "HEAD:$simple")
bundle="${LAUREL_SIMPLEINIT_BUNDLE:-${LAUREL_WORKSPACE:-$(dirname -- "$repo")}/artifacts/simpleinit-laurel-allocator.bundle}"
if [ ! -e "$simple/.git" ] || ! git -C "$simple" cat-file -e "$target^{commit}" 2>/dev/null; then
  if [ ! -f "$bundle" ]; then
    echo "Missing SimpleInit commit $target. Supply $bundle or LAUREL_SIMPLEINIT_BUNDLE." >&2
    exit 1
  fi
  git submodule init -- "$simple"
  if [ ! -e "$simple/.git" ]; then
    git clone --no-checkout "$bundle" "$simple"
    git -C "$simple" remote set-url origin https://github.com/BigfootACA/simple-init.git
    git submodule absorbgitdirs -- "$simple"
  else
    git -C "$simple" fetch "$bundle" refs/heads/port/laurel-sprout-allocator
  fi
fi
git submodule update --init --depth 1 "$simple"
# Nested modules needed by the selected pinned EDK2 toolchain and source libraries.
git -C Common/edk2 submodule update --init --depth 1 BaseTools/Source/C/BrotliCompress/brotli MdeModulePkg/Library/BrotliCustomDecompressLib/brotli CryptoPkg/Library/OpensslLib/openssl
git -C GPLDrivers/Library/SimpleInit submodule update --init --depth 1
git submodule status > "${LAUREL_WORKSPACE:-$(dirname -- "$repo")}/source-revisions.txt"
