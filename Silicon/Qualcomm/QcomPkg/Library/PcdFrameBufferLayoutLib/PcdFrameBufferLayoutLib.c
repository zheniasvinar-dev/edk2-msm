// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <Library/PcdLib.h>
#include <Library/FrameBufferLayoutLib.h>
RETURN_STATUS GetPlatformFrameBuffer(PLATFORM_FRAME_BUFFER *Layout) {
  Layout->Address = FixedPcdGet32(PcdMipiFrameBufferAddress);
  Layout->Width = FixedPcdGet32(PcdMipiFrameBufferWidth);
  Layout->Height = FixedPcdGet32(PcdMipiFrameBufferHeight);
  Layout->BitsPerPixel = FixedPcdGet32(PcdMipiFrameBufferPixelBpp);
  Layout->Stride = Layout->Width * (Layout->BitsPerPixel / 8);
  return Layout->Address && Layout->Width && Layout->Height ? RETURN_SUCCESS : RETURN_NOT_FOUND;
}
