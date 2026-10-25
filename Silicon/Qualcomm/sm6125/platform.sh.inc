# SPDX-License-Identifier: BSD-2-Clause-Patent
# Header and offsets observed in the attached Mi A3 boot_b, header v2.
function platform_build_kernel() {
  cat "${ROOTDIR}/tools/BootShim/BootShim.bin" \
    "${WORKSPACE}/Build/${DEVICE}/${_MODE}_${TOOLCHAIN}/FV/${SOC_PLATFORM}_UEFI.fd" \
    | gzip -n -c > "${WORKSPACE}/uefi-${DEVICE}-kernel"
}
function platform_build_bootimg() {
  python3 "${ROOTDIR}/tools/mkbootimg.py" \
    --kernel "${WORKSPACE}/uefi-${DEVICE}-kernel" --ramdisk "${ROOTDIR}/ramdisk" \
    --base 0 --pagesize 4096 --kernel_offset 0x8000 --ramdisk_offset 0x1000000 \
    --tags_offset 0x100 --dtb_offset 0x1f00000 --header_version 2 \
    --dtb "${ROOTDIR}/Platform/Xiaomi/sm6125/FdtBlob_compat/laurel_sprout.dtb" \
    --os_version "${BOOTIMG_OS_VERSION}" --os_patch_level "${BOOTIMG_OS_PATCH_LEVEL}" \
    -o "${OUTDIR}/boot-${DEVICE}${EXT}.img"
}
