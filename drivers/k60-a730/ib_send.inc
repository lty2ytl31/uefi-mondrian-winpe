// SPDX-License-Identifier: GPL-2.0-only
#include "ib_wire.h"
// The caller opens the K60 device interface with read and write rights.
// The private channel works without a DXGI adapter. It does not register one.
__declspec(dllexport) int K60SubmitPM4(HANDLE,const struct k60_ib *,struct k60_pixels *);
__declspec(dllexport) int K60SubmitPM4(HANDLE dev,const struct k60_ib *ib,
                                        struct k60_pixels *pixels)
{
   DWORD returned=0;
   if (!dev || dev==INVALID_HANDLE_VALUE || !ib || !pixels || ib->abi!=K60_IB_ABI ||
       !ib->width || !ib->height || ib->width>K60_MAX_SIDE || ib->height>K60_MAX_SIDE ||
       !ib->words || ib->words>K60_IB_DWORDS) return 0;
   pixels->abi=0;
   if (!DeviceIoControl(dev,K60_IB_IOCTL,(void *)ib,sizeof(*ib),pixels,
                        sizeof(*pixels),&returned,NULL) ||
       returned!=16+ib->width*ib->height*4 || pixels->abi!=K60_IB_ABI ||
       !pixels->fence || pixels->width!=ib->width || pixels->height!=ib->height) {
      pixels->abi=0;
      return 0;
   }
   return 1;
}
