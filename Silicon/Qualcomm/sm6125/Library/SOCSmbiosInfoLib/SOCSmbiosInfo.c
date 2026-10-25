// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <Library/SOCSmbiosInfoLib.h>
#include <IndustryStandard/SmBios.h>
static SMBIOS_TABLE_TYPE4 mCpu = {
  .Hdr = {EFI_SMBIOS_TYPE_PROCESSOR_INFORMATION, sizeof(SMBIOS_TABLE_TYPE4), 0},
  .Socket = 1, .ProcessorType = CentralProcessor,
  .ProcessorFamily = ProcessorFamilyIndicatorFamily2,
  .ProcessorManufacturer = 2, .ProcessorVersion = 3,
  .MaxSpeed = 2000, .Status = 0x41, .ProcessorUpgrade = ProcessorUpgradeOther,
  .L1CacheHandle = 0xFFFF, .L2CacheHandle = 0xFFFF, .L3CacheHandle = 0xFFFF,
  .CoreCount = 8, .EnabledCoreCount = 8, .ThreadCount = 8,
  .ProcessorFamily2 = ProcessorFamilyARMv8
};
static CHAR8 *mStrings[] = {"APSS", "Qualcomm", "Snapdragon 665 / SM6125", NULL};
VOID RegisterSOCSmbiosInfo(SMBIOS_LOG_SMBIOS_DATA LogSmbiosData, EFI_SMBIOS_HANDLE Type16) {
  (VOID)Type16;
  LogSmbiosData((EFI_SMBIOS_TABLE_HEADER *)&mCpu, mStrings, NULL);
}
