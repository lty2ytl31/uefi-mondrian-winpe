// SPDX-License-Identifier: GPL-2.0-only
// mondrian.dts 3e34760:5312-5321. Linux rpmh-rsc.c 5655859:41-46,
// 72-93,157-195,394-404,998-1005,1088-1097. Compare UniXNU-mondrian
// 76552b8 PongAdrenoPlatform.cpp:92-181,342-347. All offsets are bytes.
#include "rails.h"

enum {
    TCS = 0xd00, STRIDE = 0x2a0, ACTIVE = TCS+3*STRIDE, OTHER = ACTIVE+STRIDE,
    BIT3 = 8, ENABLE = 1u<<16, TRIGGER = 1u<<24, COMPLETE = 0x10100,
    CFG_AHB = 0x81004
};
struct seq {
    struct k60_power *p;
    const struct k60_access *io;
    uint32_t wait, control, idle, enable, cmd, stride, capacity;
};
static int fail(struct seq *s, enum k60_power_error f)
{
    if (!s->p->fault) s->p->fault = f;
    return 0;
}
static int valid(struct seq *s)
{
    return !s->p->fault && (s->io->live(s->io->cookie) || fail(s,RAIL_DENIED));
}
static int rd(struct seq *s, uint32_t offset, uint32_t *v)
{
    s->p->last_offset = offset;
    return valid(s) && (s->io->read(s->io->cookie,K60_RSC,offset,v) || fail(s,RAIL_IO));
}
static int wr(struct seq *s, uint32_t offset, uint32_t v)
{
    if (!valid(s)) return 0;
    s->p->last_offset = offset;
    ++s->p->writes; // count attempted writes, including uncertain completions
    if (!s->io->write(s->io->cookie,K60_RSC,offset,v)) return fail(s,RAIL_IO);
    __asm__ volatile("dsb sy" ::: "memory");
    return 1;
}
static int tick(struct seq *s)
{
    uint64_t t;
    if (!s->io->now(s->io->cookie,&t) || t < s->p->last_us) return fail(s,RAIL_CLOCK);
    s->p->last_us = t;
    return 1;
}
static int delay(struct seq *s, uint32_t us)
{
    return s->io->wait(s->io->cookie,us) || fail(s,RAIL_CLOCK);
}
static int poll(struct seq *s, uint32_t off, uint32_t mask, uint32_t wanted)
{
    if (!tick(s)) return 0;
    uint64_t begin = s->p->last_us;
    for (unsigned i=0; i<500; ++i) {
        uint32_t v;
        if (!tick(s) || !rd(s,off,&v)) return 0;
        if (s->p->last_us-begin >= 500) break;
        if ((v & mask) == wanted) return 1;
        if (!delay(s,1)) return 0;
    }
    return fail(s,RAIL_TIMEOUT);
}

int k60_pll_locked(const struct k60_access *io)
{
    uint32_t a, b, l, alpha;
    if (!io || !io->live || !io->read || !io->live(io->cookie) ||
        !io->read(io->cookie,K60_GCC,0,&a) || !(a & 0x80000000) ||
        !io->read(io->cookie,K60_GCC,0x10,&l) ||
        !io->read(io->cookie,K60_GCC,0x14,&alpha) ||
        !io->read(io->cookie,K60_GCC,0,&b) || !(b & 0x80000000)) return 0;
    // 19.2 MHz TCXO, GPLL0 = 600 MHz. Do not retune this shared PLL.
    return a!=UINT32_MAX && b!=UINT32_MAX &&
           (l & 0xffff)==31 && (alpha & 0xffff)==0x4000;
}

static int layout(struct seq *s)
{
    uint32_t id, caps;
    if (!rd(s,0,&id) || !rd(s,12,&caps)) return 0;
    unsigned major = (id>>16)&255, minor = (id>>8)&255;
    s->p->revision = (major<<8)|minor;
    s->capacity = (caps>>27)&31;
    if (((caps>>12)&63)<8 || s->capacity<2 || s->capacity>16 ||
        !((major==2 && minor==7) || major==3)) return fail(s, RAIL_VERSION);
    s->wait = major==3 ? 0x20 : 0x10;
    s->control=s->wait+4; s->idle=s->wait+8; s->enable=s->wait+12;
    s->cmd=major==3 ? 0x34 : 0x30;
    s->stride=major==3 ? 24 : 20;
    return 1;
}

// The caller must hold the active-set arbitration lock throughout. Don't
// change IRQ ownership, borrow a sleep TCS, or clear a foreign transaction.
static int idle(struct seq *s)
{
    uint32_t irq, free, mask, ctrl;
    if (!rd(s,TCS,&irq) || !rd(s,ACTIVE+s->idle,&free) ||
        !rd(s,ACTIVE+s->enable,&mask) || !rd(s,ACTIVE+s->control,&ctrl)) return 0;
    if ((irq&BIT3) || free!=1 || mask || (ctrl & ~ENABLE)) return fail(s,RAIL_BUSY);
    if (!rd(s,OTHER+s->idle,&free) || !rd(s,OTHER+s->enable,&mask)) return 0;
    if (free==1 && !mask) return 1;
    if ((mask>>s->capacity) || !mask) return fail(s,RAIL_BUSY);
    for (unsigned i=0;i<s->capacity;++i) {
        if (!(mask & (1u<<i))) continue;
        uint32_t addr;
        if (!rd(s,OTHER+s->cmd+i*s->stride+4,&addr)) return 0;
        if (addr==s->p->votes[0].address || addr==s->p->votes[1].address)
            return fail(s,RAIL_CONFLICT);
    }
    return 1;
}
static int ctrl(struct seq *s, uint32_t value)
{
    return wr(s,ACTIVE+s->control,value) &&
           poll(s,ACTIVE+s->control,UINT32_MAX,value);
}
static int clear(struct seq *s)
{
    return wr(s,TCS+8,BIT3) && poll(s,TCS+4,BIT3,0);
}
static int transaction(struct seq *s)
{
    struct k60_power *p = s->p;
    p->step=RAIL_IDLE;
    if (!idle(s)) return 0;
    p->step=RAIL_CLEAR;
    if (!ctrl(s,0) || !clear(s)) return 0;
    p->step=RAIL_PROGRAM;
    for (unsigned i=0;i<2;i++) {
        uint32_t off=ACTIVE+s->cmd+i*s->stride;
        if (!wr(s,off,0x10108) || !wr(s,off+4,p->votes[i].address) ||
            !wr(s,off+8,p->votes[i].index) ||
            !poll(s,off,UINT32_MAX,0x10108) ||
            !poll(s,off+4,UINT32_MAX,p->votes[i].address) ||
            !poll(s,off+8,UINT32_MAX,p->votes[i].index)) return 0;
    }
    if (!wr(s,ACTIVE+s->wait,3) || !poll(s,ACTIVE+s->wait,UINT32_MAX,3) ||
        !wr(s,ACTIVE+s->enable,3) || !poll(s,ACTIVE+s->enable,UINT32_MAX,3) ||
        !ctrl(s,ENABLE)) return 0;
    p->step=RAIL_TRIGGER;
    if (!tick(s)) return 0;
    uint64_t start=p->last_us;
    if (!wr(s,ACTIVE+s->control,ENABLE|TRIGGER)) return 0;
    p->step=RAIL_ACK;
    unsigned busy=0,changed=0;
    for (unsigned i=0;i<10000;i++) {
        uint32_t free,irq;
        if (!tick(s)) return 0;
        if (p->last_us-start>=100000) break;
        ++p->polls;
        for (unsigned j=0;j<2;++j) {
            if (!rd(s,ACTIVE+s->cmd+s->stride*j+12,&p->commands[j])) return 0;
            if ((p->commands[j]&COMPLETE)!=COMPLETE) changed |= 1u<<j;
        }
        if (!rd(s,ACTIVE+s->idle,&free) || !rd(s,TCS+4,&irq)) return 0;
        if (!free) busy=1;
        if (free==1 && (busy || changed==3 || (irq&BIT3)) &&
            (p->commands[0]&p->commands[1]&COMPLETE)==COMPLETE) {
            p->ack=3;
            break;
        }
        if (!delay(s,10)) return 0;
    }
    if (p->ack!=3) return fail(s,RAIL_TIMEOUT);
    p->step=RAIL_RECLAIM;
    return ctrl(s,ENABLE) && ctrl(s,0) &&
        wr(s,ACTIVE+s->enable,0) && poll(s,ACTIVE+s->enable,UINT32_MAX,0) &&
        wr(s,ACTIVE+s->wait,0) && clear(s);
}
static int cfg_running(uint32_t v)
{
    // An enabled branch in hardware-control mode can still be halted.
    return (v&1) && !(v&0x80000000u);
}
int k60_supply_live(const struct k60_access *io)
{
    uint32_t before,after;
    return io && io->live && io->read && io->live(io->cookie) &&
        io->read(io->cookie,K60_GCC,CFG_AHB,&before) && cfg_running(before) &&
        k60_pll_locked(io) && io->live(io->cookie) &&
        io->read(io->cookie,K60_GCC,CFG_AHB,&after) && cfg_running(after);
}
static int cfg_ahb(struct seq *s)
{
    const struct k60_access *io=s->io;
    uint32_t v;
    if (!valid(s) || !io->read(io->cookie,K60_GCC,CFG_AHB,&v)) return fail(s,RAIL_IO);
    if (v==UINT32_MAX) return fail(s,RAIL_IO);
    if (!(v&1)) {
        if (!valid(s)) return 0;
        ++s->p->writes;
        if (!io->write(io->cookie,K60_GCC,CFG_AHB,v|1u)) return fail(s,RAIL_IO);
        __asm__ volatile("dsb sy" ::: "memory");
    }
    if (!delay(s,10)) return 0;
    for (unsigned i=0;i<200;i++) {
        if (!valid(s) || !io->read(io->cookie,K60_GCC,CFG_AHB,&v)) return fail(s,RAIL_IO);
        s->p->cfg=v;
        if (v==UINT32_MAX) return fail(s,RAIL_IO);
        if (cfg_running(v)) return 1;
        if (!delay(s,1)) return 0;
    }
    return fail(s,RAIL_TIMEOUT);
}
enum k60_power_error k60_power_on(struct k60_power *p,const struct k60_access *io,
    const struct k60_limit *limits,const uint8_t *db,size_t n)
{
    if (!p || p->step!=RAIL_NEW) return RAIL_REUSED;
    *p=(struct k60_power){.step=RAIL_INPUT};
    struct seq s={.p=p,.io=io};
    if (!io || !io->live || !io->read || !io->write || !io->now || !io->wait ||
        !io->live(io->cookie)) return p->fault=RAIL_DENIED;
    if (!k60_plan_votes(db,n,limits,p->votes)) return p->fault=RAIL_BAD_TABLE;
    p->step=RAIL_PLL;
    if (!k60_pll_locked(io)) return p->fault=RAIL_PARENT;
    p->step=RAIL_CAPS;
    if (!layout(&s) || !transaction(&s)) return p->fault;
    p->step=RAIL_AHB;
    if (!cfg_ahb(&s)) return p->fault;
    if (!k60_supply_live(io)) return p->fault=RAIL_PARENT;
    p->step=RAIL_READY;
    return RAIL_OK;
}
