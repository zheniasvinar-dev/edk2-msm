#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
if [ "${1:-}" = --install ]; then
  command -v apt-get >/dev/null || { echo 'Install dependencies for your distribution manually; see BUILD.md' >&2; exit 1; }
  # Do not upgrade the distribution, unlock a bootloader, or reboot the host.
  apt-get install --no-install-recommends --no-upgrade -y build-essential gcc-15 g++-15 gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu acpica-tools nasm uuid-dev gettext device-tree-compiler adb fastboot python3-venv
fi
exec "$repo/scripts/check-deps.sh"
