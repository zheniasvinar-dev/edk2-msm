// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef LAUREL_PMIC_PROTOCOL_H
#define LAUREL_PMIC_PROTOCOL_H
#include <Uefi.h>
typedef EFI_STATUS (EFIAPI *LAUREL_PMIC_READ)(UINT8 Sid, UINT16 Address, UINT8 *Value);
typedef EFI_STATUS (EFIAPI *LAUREL_PMIC_OTG)(BOOLEAN Enable);
typedef EFI_STATUS (EFIAPI *LAUREL_PMIC_DRP)(BOOLEAN Enable);
typedef struct {
  LAUREL_PMIC_READ Read;
  // Restricted to PMI632's OTG enable bit, with EE ownership verification.
  LAUREL_PMIC_OTG SetOtg;
  // Only sink-only <-> DRP. Requires software VBUS control, no external VBUS
  // and OTG off; never forces source-only or overrides VBUS/fault guards.
  LAUREL_PMIC_DRP SetDrp;
} LAUREL_PMIC_PROTOCOL;
extern EFI_GUID gLaurelPmicProtocolGuid;
#define LAUREL_USB_STATE_ADDRESS 0x8FF70100U
#define LAUREL_USB_READY 0x58484349U
// Mi A3's matching smb5-reg.h: attached, debounced local source; reject
// reported water/VBUS faults and disabled Type-C. Source status must describe
// a USB sink, optionally behind a powered cable (not an audio/debug accessory).
#define LAUREL_TYPEC_MISC_REG 0x150BU
#define LAUREL_TYPEC_MODE_REG 0x1544U
#define LAUREL_TYPEC_SOURCE_REG 0x1508U
#define LAUREL_TYPEC_SOURCE_READY(Misc, Mode, Source) \
  ((((Misc) & 0x49U) == 0x49U) && (((Misc) & 0x90U) == 0) && \
   (((Mode) & 3U) == 0) && \
   ((((Source) & 0x1FU) == 4U) || (((Source) & 0x1FU) == 8U)))
#endif
