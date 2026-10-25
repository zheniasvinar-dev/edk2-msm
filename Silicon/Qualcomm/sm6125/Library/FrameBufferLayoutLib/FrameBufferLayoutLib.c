/** @file
  Read SM6125's inherited linear scanout; do not program display registers.
  SSPP offsets: trinket-sde.dtsi. Register layout: sde_hw_sspp.c.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/FrameBufferLayoutLib.h>
RETURN_STATUS GetPlatformFrameBuffer(PLATFORM_FRAME_BUFFER *Layout) {
  STATIC CONST UINTN Pipes[] = {0x05E05000, 0x05E25000, 0x05E27000};
  UINTN I; UINT32 Address, Pitch, Size, Format, Bpp;
  // PCD fallback is explicitly unverified when no live linear pipe is found.
  Layout->Address = FixedPcdGet32(PcdMipiFrameBufferAddress);
  Layout->Width = FixedPcdGet32(PcdMipiFrameBufferWidth);
  Layout->Height = FixedPcdGet32(PcdMipiFrameBufferHeight);
  Layout->BitsPerPixel = FixedPcdGet32(PcdMipiFrameBufferPixelBpp);
  Layout->Stride = Layout->Width * (Layout->BitsPerPixel / 8);
  for (I = 0; I < ARRAY_SIZE(Pipes); I++) {
    Address = MmioRead32(Pipes[I] + 0x14);
    Pitch = MmioRead32(Pipes[I] + 0x24) & 0xffff;
    Size = MmioRead32(Pipes[I]);
    Format = MmioRead32(Pipes[I] + 0x30);
    Bpp = ((Format >> 9) & 3) + 1;
    if ((Format >> 30) != 0 || (Bpp != 3 && Bpp != 4)) continue;
    if ((Size & 0xffff) != Layout->Width || (Size >> 16) != Layout->Height) continue;
    if (Pitch < Layout->Width * Bpp || Pitch % Bpp != 0 || Pitch > 16384) continue;
    if (Address < 0x5C000000 || (UINT64)Address + (UINT64)Pitch * Layout->Height + 16 > 0x5CF00000) continue;
    Layout->Address = Address;
    Layout->Stride = Pitch;
    Layout->BitsPerPixel = Bpp * 8;
    return RETURN_SUCCESS;
  }
  return RETURN_NOT_FOUND;
}
