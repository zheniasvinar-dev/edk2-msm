// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef LAUREL_PMIC_PROTOCOL_H
#define LAUREL_PMIC_PROTOCOL_H
#include <Uefi.h>
typedef EFI_STATUS (EFIAPI *LAUREL_PMIC_READ)(UINT8 Sid, UINT16 Address, UINT8 *Value);
typedef EFI_STATUS (EFIAPI *LAUREL_PMIC_OTG)(BOOLEAN Enable);
typedef struct {
  LAUREL_PMIC_READ Read;
  // Restricted to PMI632's OTG enable bit, with EE ownership verification.
  LAUREL_PMIC_OTG SetOtg;
} LAUREL_PMIC_PROTOCOL;
extern EFI_GUID gLaurelPmicProtocolGuid;
#define LAUREL_USB_STATE_ADDRESS 0x8FF70100U
#define LAUREL_USB_READY 0x58484349U
#endif
