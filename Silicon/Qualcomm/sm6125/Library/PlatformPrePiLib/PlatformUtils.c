#include <Library/PcdLib.h>
#include <Library/ArmLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/HobLib.h>
#include <Library/SerialPortLib.h>
#include <Library/PrintLib.h>
#include <Library/BaseLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/PlatformPrePiLib.h>
#include <Library/FrameBufferLayoutLib.h>

#include "PlatformUtils.h"


VOID InitializeSharedUartBuffers(VOID) {
  PLATFORM_FRAME_BUFFER Layout;
  GetPlatformFrameBuffer(&Layout);
  ZeroMem((VOID *)(UINTN)(Layout.Address + (UINT64)Layout.Stride * Layout.Height), sizeof(INTN) * 2);
}

VOID UartInit(VOID)
{
  InitializeSharedUartBuffers();

  SerialPortInitialize();

  DEBUG((EFI_D_INFO, "\nRenegade Project edk2-msm (AArch64)\n"));
  DEBUG(
      (EFI_D_INFO, "Firmware version %s built %a %a\n\n",
       (CHAR16 *)PcdGetPtr(PcdFirmwareVersionString), __TIME__, __DATE__));
}

VOID PlatformInitialize()
{
  PLATFORM_FRAME_BUFFER Layout;
  MmioWrite32(0x0F017008, 0); // APSS WDT EN, downstream watchdog-v2 driver
  ZeroMem((VOID *)(UINTN)0x616C0000, 12);
  GetPlatformFrameBuffer(&Layout);
  ZeroMem((VOID *)(UINTN)Layout.Address, (UINTN)Layout.Stride * Layout.Height);
  UartInit();
  DEBUG((DEBUG_ERROR, "[LAUREL] FB=%08lx STRIDE=%u BPP=%u\n", Layout.Address, Layout.Stride, Layout.BitsPerPixel));
  DEBUG((DEBUG_ERROR, "[LAUREL] PREPI C ENTRY EL=%u\n", ArmReadCurrentEL()));
  DEBUG((DEBUG_ERROR, "[LAUREL] VIG addr=%08x stride=%08x fmt=%08x\n",
    MmioRead32(0x05E05014), MmioRead32(0x05E05024), MmioRead32(0x05E05030)));
  DEBUG((DEBUG_ERROR, "[LAUREL] DMA0 addr=%08x stride=%08x fmt=%08x\n",
    MmioRead32(0x05E25014), MmioRead32(0x05E25024), MmioRead32(0x05E25030)));
  DEBUG((DEBUG_ERROR, "[LAUREL] DMA1 addr=%08x stride=%08x fmt=%08x\n",
    MmioRead32(0x05E27014), MmioRead32(0x05E27024), MmioRead32(0x05E27030)));
}
