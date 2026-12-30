// SPDX-License-Identifier: BSD-2-Clause-Patent
// Mi A3 bootstrap map. See HARDWARE_ANALYSIS.md for source and allocation policy.
#include <Library/BaseLib.h>
#include <Library/PcdLib.h>
#include <libfdt.h>
#include <Library/PlatformMemoryMapLib.h>
#if LAUREL_GUI_BOOT || LAUREL_USB_ENABLE || LAUREL_NATIVE_UFS_ENABLE
#define PORT_STATE_TYPE EfiACPIMemoryNVS
#else
#define PORT_STATE_TYPE BsData
#endif
static ARM_MEMORY_REGION_DESCRIPTOR_EX mMap[] = {
  {"DXE Heap",      0x80000000, 0x0FF70000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK},
  // ACPI _STA reads the host-ready word after ExitBootServices. Keep it NVS.
  {"Port State",    0x8FF70000, 0x00010000, AddMem, SYS_MEM, SYS_MEM_CAP, PORT_STATE_TYPE, WRITE_BACK},
  {"CPU Vectors",   0x8FF80000, 0x00010000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"PrePi Work",    0x8FF90000, 0x00030000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"UEFI Stack",    0x8FFC0000, 0x00040000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"UEFI FD",       0x90000000, 0x00800000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"Display Reserved",0x5C000000,0x01000000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, UNCACHED_UNBUFFERED},
  {"GIC Distributor",0x0F200000,0x00020000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"GIC Redistributors",0x0F300000,0x00100000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"APSS Watchdog", 0x0F017000,0x00001000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, NS_DEVICE},
  {"Ramoops", 0x61600000,0x00100000,AddMem,MEM_RES,SYS_MEM_CAP,Reserv,UNCACHED_UNBUFFERED},
  {"UFS HCI",0x04804000,0x00003000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
  {"MDP inherited",0x05E00000,0x00085000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
#if LAUREL_GUI_BOOT
  // Live DT: SPMI v5 core, APID ownership table, read-only observer window,
  // SM6125 TLMM West/South tiles and QUPv3 GENI I2C2 (FT3518 touchscreen).
  {"TLMM West",0x00500000,0x00100000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
  {"TLMM South",0x00900000,0x00100000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
  {"SPMI Core",0x01C40000,0x00002000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
  {"SPMI Config",0x01C0A000,0x00026000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
  {"SPMI Observer",0x03E00000,0x00100000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
  {"QUPv3 GENI I2C2",0x04A88000,0x00004000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
#endif
#if LAUREL_GUI_BOOT || LAUREL_USB_ENABLE
  {"GCC",0x01400000,0x001F0000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
#endif
#if LAUREL_USB_ENABLE
  {"SPMI Write",0x01E00000,0x02000000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
  {"QUSB2 PHY",0x01613000,0x00001000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
  {"USB DWC3",0x04E00000,0x00100000,AddDev,MMAP_IO,UNCACHEABLE,MmIO,NS_DEVICE},
#endif
  // Upper RAM exists in the live ABL FDT and recovery iomem. Reserve the
  // union of downstream and upstream Mi A3 upper-memory carve-outs.
  {"Upper RAM A",0x90800000,0x62800000,AddMem,SYS_MEM,SYS_MEM_CAP,Conv,WRITE_BACK},
  {"Upper DSP reserve",0xF3000000,0x00C00000,HobOnlyNoCacheSetting,MEM_RES,SYS_MEM_CAP,Reserv,NS_DEVICE},
  {"Upper RAM B",0xF3C00000,0x0BF00000,AddMem,SYS_MEM,SYS_MEM_CAP,Conv,WRITE_BACK},
  {"Legacy MiA3 logs",0xFFB00000,0x00241000,HobOnlyNoCacheSetting,MEM_RES,SYS_MEM_CAP,Reserv,NS_DEVICE},
  {"Upper RAM C",0xFFD41000,0x3FEBF000,AddMem,SYS_MEM,SYS_MEM_CAP,Conv,WRITE_BACK},
  {"QSEE TA reserve",0x13FC00000,0x00400000,HobOnlyNoCacheSetting,MEM_RES,SYS_MEM_CAP,Reserv,NS_DEVICE},
  {"Bootloader DTB",0,0,AddMem,SYS_MEM,SYS_MEM_CAP,BsData,WRITE_BACK},
  {"Terminator",0,0,0,0,0,0,0}
};
ARM_MEMORY_REGION_DESCRIPTOR_EX *GetPlatformMemoryMap(VOID) {
  // PrePi saves the ABL x0 handoff before calling this library. Keep that exact
  // blob mapped after enabling the MMU (SMBIOS and DT consumers still read it).
  UINTN Fdt = *(UINTN *)(UINTN)FixedPcdGet64(PcdDeviceTreeStore);
  UINTN Size;
  if (Fdt >= 0x40000000 && Fdt < 0x80000000 &&
      fdt_check_header((VOID *)Fdt) == 0) {
    Size = fdt_totalsize((VOID *)Fdt);
    if (Size != 0 && Size <= SIZE_2MB && Fdt + Size <= 0x80000000) {
      mMap[ARRAY_SIZE(mMap)-2].Address = Fdt & ~(UINTN)EFI_PAGE_MASK;
      mMap[ARRAY_SIZE(mMap)-2].Length = ALIGN_VALUE(Fdt + Size, EFI_PAGE_SIZE) - mMap[ARRAY_SIZE(mMap)-2].Address;
    }
  }
  return mMap;
}
