#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
if [ "$#" -ne 2 ]; then
  echo "Usage: $0 linux-6.1.176-source output-directory" >&2; exit 2
fi
kernel=$(realpath -- "$1")
mkdir -p -- "$2"
out=$(realpath -- "$2")
patchfile="$repo/tools/LinuxProbe/patches/0001-opt-in-legacy-smccc-diagnostic.patch"
if ! rg -q '^SUBLEVEL = 176$' "$kernel/Makefile" || ! rg -q '^PATCHLEVEL = 1$' "$kernel/Makefile"; then
  echo "This diagnostic patch/configuration was prepared for Linux 6.1.176." >&2; exit 2
fi
if ! rg -q 'arm_smccc.force_legacy' "$kernel/drivers/firmware/smccc/smccc.c"; then
  patch -d "$kernel" -p1 < "$patchfile"
fi
make -C "$kernel" O="$out/build" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- HOSTCC=gcc-15 defconfig
# Preserve the architecture's default CPU erratum workarounds while reducing
# the rest of the configuration to core EFI/ACPI and framebuffer support.
cp "$repo/tools/LinuxProbe/minimal.config" "$out/selected.config"
rg '^CONFIG_(ARM64_ERRATUM_|QCOM_FALKOR_ERRATUM_|QCOM_QDF2400_ERRATUM_).*=' "$out/build/.config" >> "$out/selected.config" || true
KCONFIG_ALLCONFIG="$out/selected.config" make -C "$kernel" O="$out/build" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- HOSTCC=gcc-15 allnoconfig
for feature in EFI EFI_STUB EFI_GENERIC_STUB_INITRD_CMDLINE_LOADER EFI_EARLYCON ACPI ARM_GIC_V3 ARM_ARCH_TIMER BLK_DEV_INITRD RD_GZIP BINFMT_ELF DEVTMPFS PROC_FS SYSFS FRAMEBUFFER_CONSOLE FB_EFI; do
  if ! rg -q "^CONFIG_${feature}=y$" "$out/build/.config"; then
    echo "Required kernel feature not enabled: CONFIG_$feature" >&2; exit 1
  fi
done
make -C "$kernel" O="$out/build" -j"${LINUX_BUILD_JOBS:-8}" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- HOSTCC=gcc-15 Image
cp "$out/build/arch/arm64/boot/Image" "$out/Image"
cp "$out/build/.config" "$out/kernel.config"
python3 - "$out" "$patchfile" <<'PY'
import hashlib,json,sys
from pathlib import Path
out=Path(sys.argv[1]); patch=Path(sys.argv[2])
digest=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
report={'source_url':'https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.1.176.tar.xz',
 'source_archive_sha256':'aa19772dba40e9737356c00d0671cdedbe26cc895eff062868f0a1f688ae44f6',
 'patch_sha256':digest(patch),'kernel_sha256':digest(out/'Image'),
 'config_sha256':digest(out/'kernel.config'),
 'compatibility':'Opt-in arm_smccc.force_legacy; no firmware partition changes',
 'hardware_status':'UNTESTED'}
(out/'build-manifest.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report,indent=2))
PY
