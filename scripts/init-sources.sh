#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cd -- "$repo"
git submodule update --init --depth 1 Common/edk2 Common/edk2-platforms Platform/EFI_Binaries GPLDrivers/Library/SimpleInit
# Nested modules needed by the selected pinned EDK2 toolchain and source libraries.
git -C Common/edk2 submodule update --init --depth 1 BaseTools/Source/C/BrotliCompress/brotli MdeModulePkg/Library/BrotliCustomDecompressLib/brotli CryptoPkg/Library/OpensslLib/openssl
git -C GPLDrivers/Library/SimpleInit submodule update --init --depth 1
git submodule status > "${LAUREL_WORKSPACE:-$(dirname -- "$repo")}/source-revisions.txt"
