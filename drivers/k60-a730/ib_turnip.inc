// SPDX-License-Identifier: GPL-2.0-only
// Included at the end of the pinned tu_clear_blit.cc. A diagnostic IB path,
// independent of WSI, vkQueueSubmit and the system Vulkan loader.
#include "ib_wire.h"
extern "C" __declspec(dllexport) int K60EncodeR2D(k60_ib*,uint32_t,uint32_t,const k60_fill*,unsigned);
extern "C" __declspec(dllexport) int
K60EncodeR2D(k60_ib *out, uint32_t w, uint32_t h, const k60_fill *r, unsigned n)
{
   if (!out || !r || !w || !h || w>K60_MAX_SIDE || h>K60_MAX_SIDE ||
       !n || n>K60_MAX_DRAWS) return 0;
   memset(out,0,sizeof(*out));
   for (unsigned i=0;i<n;i++)
      if (!r[i].w || !r[i].h || r[i].x>=w || r[i].w>w-r[i].x ||
          r[i].y>=h || r[i].h>h-r[i].y) return 0;
   if (r[0].w!=w || r[0].h!=h) return 0; // fully define the destination
   tu_cs cs;
   tu_cs_init_external(&cs,nullptr,out->pm4,out->pm4+K60_IB_DWORDS,0,true);
   cs.reserved_end=cs.end;
   constexpr auto fmt=PIPE_FORMAT_R8G8B8A8_UNORM;
   r2d_setup_common<A7XX>(nullptr,&cs,fmt,fmt,VK_IMAGE_ASPECT_COLOR_BIT,0,true,false,false);
   for (unsigned i=0;i<n;i++) {
      VkClearValue v={};
      for (unsigned j=0;j<4;j++) v.color.float32[j]=((r[i].rgba>>(j*8))&255)/255.0f;
      r2d_clear_value(nullptr,&cs,fmt,&v);
      r2d_coords<A7XX>(nullptr,&cs,{int32_t(r[i].x),int32_t(r[i].y)},blt_no_coord,{r[i].w,r[i].h});
      r2d_dst_buffer(&cs,fmt,0,(w*4+63)&~63u,fmt);
      tu_cs_emit_pkt7(&cs,CP_BLIT,1);
      tu_cs_emit(&cs,CP_BLIT_0_OP(BLIT_OP_SCALE));
      tu_cs_emit_wfi(&cs);
   }
   if (cs.cur!=out->pm4+10+16*n) return 0;
   out->width=w;
   out->height=h;
   out->words=cs.cur-out->pm4;
   out->abi=K60_IB_ABI;
   return 1;
}
