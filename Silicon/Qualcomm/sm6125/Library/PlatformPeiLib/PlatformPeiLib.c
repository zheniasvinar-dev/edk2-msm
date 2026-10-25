/** @file
  Mi A3 source-only PrePi handoff. No fabricated Qualcomm binary-driver ABI.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <PiPei.h>
#include <Library/HobLib.h>
#include <Library/DebugLib.h>
#include <Library/PcdLib.h>
EFI_STATUS EFIAPI PlatformPeim(VOID) {
  DEBUG((DEBUG_ERROR, "[LAUREL] MMU + HOB READY\n"));
  BuildFvHob(PcdGet64(PcdFvBaseAddress), PcdGet32(PcdFvSize));
  return EFI_SUCCESS;
}
