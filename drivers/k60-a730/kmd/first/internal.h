// SPDX-License-Identifier: GPL-2.0-only
#ifndef K60_FIRST_INTERNAL_H
#define K60_FIRST_INTERNAL_H
#include "first.h"
#include "PongAdrenoCpProfile.h"

struct engine {
    struct a730_attempt *a;
    const struct a730_memory *memory;
    const struct a730_io *io;
    const struct a730_fw *fw;
};

static inline void flush_io(void) { __asm__ volatile ("dsb sy" ::: "memory"); }
static inline int stop(struct engine *e, enum a730_failure f)
{
    if (e->a->fault == PASS) e->a->fault = f;
    return 0;
}
static inline int tick(struct engine *e)
{
    uint64_t t;
    if (!e->io->now(e->io->cookie, &t) || t < e->a->last_us)
        return stop(e, TIME_FAIL);
    e->a->last_us = t;
    return 1;
}
static inline int pause_us(struct engine *e, unsigned us)
{
    return e->io->delay(e->io->cookie, us) || stop(e, TIME_FAIL);
}
static inline int observe(struct engine *e, enum a730_window window, uint32_t index,
                          uint32_t *v)
{
    if (e->a->fault) return 0;
    e->a->window = window;
    e->a->reg = index;
    if (index > (UINT32_MAX >> 2) ||
        !e->io->read(e->io->cookie, window, index * 4, v)) return stop(e, MMIO_FAIL);
    e->a->observed = *v;
    return 1;
}
static inline int program(struct engine *e, enum a730_window window,
                          uint32_t index, uint32_t v)
{
    if (e->a->fault) return 0;
    e->a->window = window;
    e->a->reg = index;
    if (index > (UINT32_MAX >> 2) ||
        !e->io->write(e->io->cookie, window, index * 4, v)) return stop(e, MMIO_FAIL);
    ++e->a->writes;
    return 1;
}
static inline int rd(struct engine *e, uint32_t index, uint32_t *v)
{
    return observe(e, ADRENO, index, v);
}
static inline int wr(struct engine *e, uint32_t index, uint32_t v)
{
    return program(e, ADRENO, index, v);
}
static inline int expect(struct engine *e, uint32_t index, uint32_t mask, uint32_t wanted)
{
    uint32_t value;
    return rd(e,index,&value) && ((value & mask) == wanted || stop(e, BUSY));
}
// KGSL 9ae3998 kgsl_gmu_core.h:132-140 and adreno_hfi.h:42-48.
// Poll the raw status with host delivery masked. Do not acknowledge a
// watchdog, AHB/fence error or CM3 fault as an ordinary HFI reply.
static inline int gmu_quiet(struct engine *e)
{
    uint32_t ao, hfi;
    if (!rd(e,GEN7_GMU_AO_HOST_INTERRUPT_STATUS,&ao) ||
        !rd(e,GEN7_GMU_GMU2HOST_INTR_INFO,&hfi)) return 0;
    return (!(ao & 0x29) && !(hfi & (1u<<15))) || stop(e,HW_FAULT);
}
static inline int alive(struct engine *e)
{
    if (e->a->fault) return 0;
    if (!e->io->healthy(e->io->cookie)) return stop(e,HW_FAULT);
    if (!gmu_quiet(e)) return 0;
    if (e->a->phase >= CONFIG) {
        // Loss of GX or the firmware link makes CP reads unreliable.
        uint32_t fw, hfi, gx;
        if (!rd(e,GEN7_GMU_CM3_FW_INIT_RESULT,&fw) ||
            !rd(e,GEN7_GMU_HFI_CTRL_STATUS,&hfi) ||
            !rd(e,GEN7_GMU_GFX_PWR_CLK_STATUS,&gx)) return 0;
        if ((fw&0xfff)!=0x100 || !(hfi&1) || (gx&3)) return stop(e,HW_FAULT);
    }
    return 1;
}
#define LENGTH(a) (sizeof(a)/sizeof((a)[0]))
int a730_first_cp(struct engine *e);
#endif
