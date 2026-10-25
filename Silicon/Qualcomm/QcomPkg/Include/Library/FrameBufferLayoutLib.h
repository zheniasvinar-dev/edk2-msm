// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef FRAME_BUFFER_LAYOUT_LIB_H
#define FRAME_BUFFER_LAYOUT_LIB_H
#include <Base.h>
typedef struct {
  UINT64 Address;
  UINT32 Width;
  UINT32 Height;
  UINT32 Stride; // bytes, includes scanout padding
  UINT32 BitsPerPixel;
} PLATFORM_FRAME_BUFFER;
RETURN_STATUS GetPlatformFrameBuffer(PLATFORM_FRAME_BUFFER *Layout);
#endif
