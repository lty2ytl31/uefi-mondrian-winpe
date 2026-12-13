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
static inline int alive(struct engine *e)
{
    if (e->a->fault) return 0;
    return e->io->healthy(e->io->cookie) || stop(e, HW_FAULT);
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
#define LENGTH(a) (sizeof(a)/sizeof((a)[0]))
int a730_first_cp(struct engine *e);
#endif
