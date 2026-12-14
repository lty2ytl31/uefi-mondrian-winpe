// SPDX-License-Identifier: GPL-2.0-only
// A730v3 linear R8G8B8A8. Mesa 3b45ed48 tu_clear_blit.cc:287-305,
// 427-501,656-766,797-821. No indirect buffer, shader or input from user mode.
#include "../../render/pattern.h"

enum {
    TARGET_OFFSET = 256, PITCH = 128, PAGE_WORDS = 1024,
    FRAME_SLOT = 16, // avoid both CP and BV read pointers, and the first fence
    BOOT_END = 23, FRAME_END = BOOT_END+20+K60_RECTS*16+8
};
_Static_assert(TARGET_OFFSET+PITCH*K60_HEIGHT+64<=4096 &&
               PITCH%64==0 && PITCH>=4*K60_WIDTH, "linear image bounds");
_Static_assert(FRAME_END<8192,"single ring without wrap");

static uint32_t canary(unsigned i)
{
    return 0x4b600000u^i; // alpha cannot be confused with an opaque pixel
}
static uint32_t type4(uint32_t reg,uint32_t count)
{
    return 0x40000000u | (odd(reg)<<27) | (reg<<8) | (odd(count)<<7) | count;
}

static int collect_frame(struct engine *e,volatile uint32_t *page,
                         volatile uint32_t *shadow,uint32_t fence)
{
    struct a730_attempt *a=e->a;
    struct k60_frame *f=&a->frame;
    a->phase=READBACK;
    flush_io();
    if (shadow[FRAME_SLOT]!=fence || shadow[1]!=a->seq || page[0]!=a->tag)
        return stop(e,STALE);
    for (unsigned i=1;i<PAGE_WORDS;i++) {
        unsigned pixel=i-TARGET_OFFSET/4;
        unsigned x=pixel%(PITCH/4), y=pixel/(PITCH/4);
        uint32_t actual=page[i];
        if (y<K60_HEIGHT && x<K60_WIDTH) {
            if (actual!=k60_expected(x,y)) return stop(e,FRAME_COLOR);
            f->pixels[y*K60_WIDTH+x]=actual;
        } else if (actual!=canary(i)) return stop(e,FRAME_GUARD);
    }
    flush_io();
    if (!good(e) || !expect(e,GEN7_CP_RB_RPTR,UINT32_MAX,FRAME_END) ||
        !expect(e,GEN7_CP_RB_WPTR,UINT32_MAX,FRAME_END) ||
        !expect(e,GEN7_GMU_AHB_FENCE_STATUS,1,0)) return 0;
    if (shadow[FRAME_SLOT]!=fence || shadow[1]!=a->seq || page[0]!=a->tag)
        return stop(e,STALE);
    f->width=K60_WIDTH;
    f->height=K60_HEIGHT;
    f->format=K60_RGBA8;
    f->generation=a->seq;
    f->fence=fence;
    f->rectangles=K60_RECTS;
    f->checksum=k60_frame_hash(f->pixels);
    f->version=K60_FRAME_VERSION;
    return 1;
}

static int offscreen(struct engine *e)
{
    struct a730_attempt *a=e->a;
    volatile uint32_t *ring=(volatile uint32_t *)e->memory->buf[RING].cpu;
    volatile uint32_t *shadow=(volatile uint32_t *)e->memory->buf[SHADOW].cpu;
    volatile uint32_t *page=(volatile uint32_t *)e->memory->buf[SCRATCH].cpu;
    const uint32_t fence=k60_frame_fence(a->seq);
    a->phase=OFFSCREEN;
    if (a->wptr!=BOOT_END || a->rptr!=BOOT_END || a->scratch!=a->tag ||
        a->fence!=a->seq || shadow[1]!=a->seq || shadow[FRAME_SLOT] ||
        page[0]!=a->tag || a->frame.version) return stop(e,STALE);
    if (!good(e) || !expect(e,GEN7_CP_RB_WPTR,UINT32_MAX,BOOT_END) ||
        !expect(e,GEN7_CP_RB_RPTR,UINT32_MAX,BOOT_END)) return 0;
    for (unsigned i=1;i<PAGE_WORDS;i++) {
        if (page[i]) return stop(e,STALE);
        page[i]=canary(i);
    }
    unsigned at=BOOT_END;
    // A7xx first generation. Four CCUs, 256 KiB depth per CCU, sysmem.
    // tu_cmd_buffer.cc:432-447,732-787,2233-2254; fd6_gmem_cache.h:66-81.
    // A7xx CCU_CLEAN_COLOR precedes INVALIDATE_COLOR. Never use A6xx IDs.
    ring[at++]=type7(0x26,0);
    ring[at++]=type7(0x46,1); ring[at++]=33;
    ring[at++]=type7(0x46,1); ring[at++]=25;
    ring[at++]=type4(0x8e07,1); ring[at++]=0x68;
    ring[at++]=type4(0x88e5,1); ring[at++]=0x80000000u;
    ring[at++]=type7(0x26,0);
    ring[at++]=type4(0x8c01,1); ring[at++]=0;          // RB_A2D_PIXEL_CNTL
    ring[at++]=type4(0x8c00,1); ring[at++]=0xf03080;   // RB solid, all channels
    ring[at++]=type4(0x8400,1); ring[at++]=0xf03080;   // GRAS
    ring[at++]=type4(0xb2d2,1); ring[at++]=1u<<29;     // TPL1, TEX_2D
    ring[at++]=type4(0xa9bf,1); ring[at++]=0xf180;     // SP, float output
    for (unsigned i=0;i<K60_RECTS;i++) {
        const struct k60_rect *r=&k60_scene[i];
        unsigned right=r->x+r->width, bottom=r->y+r->height;
        if (!r->width || !r->height || right>K60_WIDTH || bottom>K60_HEIGHT)
            return stop(e,BAD_INPUT);
        ring[at++]=type4(0x8c2c,4);
        ring[at++]=r->r; ring[at++]=r->g; ring[at++]=r->b; ring[at++]=255;
        ring[at++]=type4(0x8405,2);
        ring[at++]=r->x | ((uint32_t)r->y<<16);
        ring[at++]=(right-1) | ((bottom-1)<<16);
        ring[at++]=type4(0x8c17,4);
        ring[at++]=0x30; // TILE6_LINEAR, WZYX, FMT6_8_8_8_8_UNORM
        ring[at++]=a730_layout[SCRATCH].va+TARGET_OFFSET;
        ring[at++]=0; ring[at++]=PITCH/64;
        ring[at++]=type7(0x2c,1); ring[at++]=3;         // CP_BLIT SCALE
        ring[at++]=type7(0x26,0);                       // order overlaps
    }
    ring[at++]=type7(0x46,1); ring[at++]=33;
    ring[at++]=type7(0x26,0);
    ring[at++]=type7(0x46,4); ring[at++]=0x08000031;    // CACHE_CLEAN + write
    ring[at++]=a730_layout[SHADOW].va+4*FRAME_SLOT;
    ring[at++]=0; ring[at++]=fence;
    flush_io();
    if (at!=FRAME_END || shadow[FRAME_SLOT] || page[0]!=a->tag)
        return stop(e,STALE);
    if (!good(e) || !tick(e)) return 0;
    uint64_t start=a->last_us;
    a->wptr=at;
    if (!wr(e,GEN7_CP_RB_WPTR,at)) return 0;
    flush_io();
    if (!expect(e,GEN7_GMU_AHB_FENCE_STATUS,1,0) ||
        !expect(e,GEN7_CP_RB_WPTR,UINT32_MAX,at)) return 0;
    for (unsigned count=0;count<5000;count++) {
        uint32_t status;
        if (!tick(e) || !good(e) || !rd(e,GEN7_CP_RB_RPTR,&a->rptr) ||
            !rd(e,GEN7_RBBM_STATUS,&status)) return 0;
        if (a->last_us-start>=500000) break;
        flush_io();
        uint32_t completed=shadow[FRAME_SLOT];
        if (a->rptr<BOOT_END || a->rptr>at || (completed && completed!=fence))
            return stop(e,STALE);
        if (completed==fence && a->rptr==at && !(status&(1u<<23)))
            return collect_frame(e,page,shadow,fence);
        if (!pause_us(e,100)) return 0;
    }
    return stop(e,TIMEOUT);
}
