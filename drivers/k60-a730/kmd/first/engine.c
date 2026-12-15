// SPDX-License-Identifier: GPL-2.0-only
// Qualcomm KGSL 9ae3998 adreno_gen7_gmu.c:1594-1675,2294-2354,2425-2460.
// UniXNU-mondrian 76552b8 PongAdrenoPlatform.cpp:269-279,332-378,
// PongAdrenoGmu.c:94-172,188-274 and PongAdrenoCp.cpp:26-27,335-361.
#include "internal.h"
#include "PongAdrenoClocks.h"

// The two IOVA spaces are disjoint contexts. SQE is read/execute only.
// No WDDM client, framebuffer or user memory is present in either context.
const struct a730_layout a730_layout[NBUF] = {
    [CACHE]    = {0x4000,     0xffc000, GMU_DOMAIN, READ_GPU | WRITE_GPU | FETCH_GPU | PRIV_GPU},
    [DUMMY]    = {0x60000000, 0x2000,   GMU_DOMAIN, READ_GPU | WRITE_GPU},
    [HFI]      = {0x60002000, 0x4000,   GMU_DOMAIN, READ_GPU | WRITE_GPU},
    [LOGBUF]   = {0x60006000, 0x4000,   GMU_DOMAIN, READ_GPU | WRITE_GPU},
    [SQE_CODE] = {0x100000,   0x13000,  GPU_DOMAIN, READ_GPU | FETCH_GPU},
    [RING]     = {0x200000,   0x8000,   GPU_DOMAIN, READ_GPU | WRITE_GPU},
    [SHADOW]   = {0x300000,   0x1000,   GPU_DOMAIN, READ_GPU | WRITE_GPU},
    [RESTORE]  = {0x301000,   0x1000,   GPU_DOMAIN, READ_GPU | WRITE_GPU},
    [SCRATCH]  = {0x302000,   0x1000,   GPU_DOMAIN, READ_GPU | WRITE_GPU}
};

static int disjoint(uintptr_t p, size_t n, uintptr_t q, size_t m)
{
    return p && q && n && m && p <= UINTPTR_MAX - n && q <= UINTPTR_MAX - m &&
           (p + n <= q || q + m <= p);
}

static int inputs(const struct engine *e, const uint8_t *db)
{
    const struct a730_fw *f = e->fw;
    if (!f || !e->memory || !db || f->copies != 4 || f->allocations != 11 ||
        f->sqe_version != 0x01730158 || f->gmu_version != 0x40000007 ||
        f->sqe.len != 74672 || f->zap.len != 2236 || !f->metadata.len) return 0;
    // Only accept the four pinned GMU segments. Literal addresses are GMU VAs.
    static const uint32_t va[] = {0, 0x4000, 0x10007f98, 0x10007fdc};
    static const uint32_t size[] = {476, 56492, 40, 24};
    for (unsigned j = 0; j < 4; j++)
        if (!f->copy[j].data || f->copy[j].va != va[j] ||
            f->copy[j].bytes != size[j]) return 0;
    for (unsigned i = 0; i < NBUF; i++) {
        uintptr_t p = (uintptr_t)e->memory->buf[i].cpu;
        size_t n = e->memory->buf[i].bytes;
        if ((p & 4095) || n != a730_layout[i].size ||
            !disjoint(p,n,(uintptr_t)db,A730_DB_BYTES) ||
            !disjoint(p,n,(uintptr_t)e->io,sizeof(*e->io)) ||
            !disjoint(p,n,(uintptr_t)e->a,sizeof(*e->a)) ||
            !disjoint(p,n,(uintptr_t)e->memory,sizeof(*e->memory)) ||
            !disjoint(p,n,(uintptr_t)f,sizeof(*f)) ||
            !disjoint(p,n,(uintptr_t)f->sqe.p,f->sqe.len) ||
            !disjoint(p,n,(uintptr_t)f->zap.p,f->zap.len) ||
            !disjoint(p,n,(uintptr_t)f->metadata.p,f->metadata.len)) return 0;
        for (unsigned j = 0; j < 4; j++)
            if (!disjoint(p,n,(uintptr_t)f->copy[j].data,f->copy[j].bytes)) return 0;
        for (unsigned j = 0; j < i; j++)
            if (!disjoint(p,n,(uintptr_t)e->memory->buf[j].cpu,a730_layout[j].size)) return 0;
    }
    return 1;
}

// Adapt the checked SM8475 clock operations (0 means success in this interface).
static int c_read(void *p, PongClockWindow w, size_t off, uint32_t *v)
{
    return !observe(p, w == PongClockGcc ? GCC_CTRL : ADRENO,
                    (uint32_t)(off / 4) + (w == PongClockGcc ? 0 : 0x24000), v);
}
static int c_write(void *p, PongClockWindow w, size_t off, uint32_t value)
{
    return !program(p, w == PongClockGcc ? GCC_CTRL : ADRENO,
                    (uint32_t)(off / 4) + (w == PongClockGcc ? 0 : 0x24000), value);
}
static int c_barrier(void *p) { (void)p; flush_io(); return 0; }
static int c_now(void *p, uint64_t *t)
{
    struct engine *e = p;
    if (!tick(e)) return 1;
    *t = e->a->last_us;
    return 0;
}
static int c_wait(void *p, unsigned us) { return !pause_us(p, us); }
static int c_parents(void *p)
{
    struct engine *e = p;
    return !e->io->parents(e->io->cookie);
}

// K60 V5, 2026-12-15: a full mask write read back as 0xff00003f.
// Accept only the two observed/modelled encodings. KGSL 9ae3998
// kgsl_gmu_core.h:132-140 requires watchdog, fence and AHB bits.
static int ao_masked(struct engine *e)
{
    uint32_t v;
    if (!rd(e,GEN7_GMU_AO_HOST_INTERRUPT_MASK,&v)) return 0;
    return v==UINT32_MAX || v==0xff00003fu || stop(e,BUSY);
}

static int start_cx(struct engine *e)
{
    uint32_t state;
    PongClockState clocks = {0};
    PongClockResult result;
    PongClockOps ops = {e, c_read, c_write, c_barrier, c_now, c_wait, c_parents};
    if (c_parents(e)) return stop(e, NO_LEASE);
    if (c_read(e, PongClockGcc, 0x81004, &state) || !(state & 1) ||
        c_read(e, PongClockGpucc, 0x905c, &state) || (state & 0x80000000))
        return stop(e, BUSY);
    e->a->retain = 1;  // All later failures require owner-controlled recovery.
    PongClockStatus rc = PongAdrenoEnableCxClocks(&ops, &clocks, &result);
    e->a->clock_phase = result.phase;
    if (rc != PongClockSuccess || !clocks.ready) return stop(e, CLOCK_FAIL);
    if (!expect(e, GEN7_GMU_CM3_SYSRESET, UINT32_MAX, 1) ||
        !expect(e, GEN7_GMU_HFI_CTRL_STATUS, 1, 0) ||
        // KGSL 9ae3998 adreno_gen7_gmu.c:739-749. Observe an actual
        // cold GX rail before accepting an all-zero status after HFI.
        !expect(e, GEN7_GMU_GFX_PWR_CLK_STATUS, 1, 1) ||
        !observe(e, RSC_CTRL, GEN7_RSCC_SEQ_BUSY_DRV0, &state) || state)
        return stop(e, BUSY);
    // Polling only. Preserve any pre-existing fault for board recovery.
    // KGSL 9ae3998 adreno_gen7_gmu.c:658-674,1497-1529.
    if (!gmu_quiet(e) ||
        !wr(e,GEN7_GMU_GMU2HOST_INTR_MASK,UINT32_MAX) ||
        !wr(e,GEN7_GMU_AO_HOST_INTERRUPT_MASK,UINT32_MAX)) return 0;
    flush_io();
    return expect(e,GEN7_GMU_GMU2HOST_INTR_MASK,UINT32_MAX,UINT32_MAX) &&
           ao_masked(e) &&
           gmu_quiet(e);
}

static int poll_reg(struct engine *e, uint32_t reg, uint32_t mask, uint32_t expected)
{
    if (!tick(e)) return 0;
    uint64_t start = e->a->last_us;
    for (unsigned i = 0; i < 10000; i++) {
        uint32_t word, fw;
        if (!alive(e) || !tick(e)) return 0;
        if (e->a->last_us - start >= 100000) break;
        if (!rd(e,GEN7_GMU_CM3_FW_INIT_RESULT,&fw) || (fw & 0xe00)) return stop(e,HW_FAULT);
        if (!rd(e,reg,&word)) return 0;
        if ((word & mask) == expected) return 1;
        if (!pause_us(e,10)) return 0;
    }
    return stop(e, TIMEOUT);
}

static int start_cm3(struct engine *e)
{
    static const uint32_t setup[][2] = {
        {4, 1u<<24}, {0xb,1}, {0xe,0}, {0xd,0}, {0x10,0}, {0xf,0},
        {0x12,0x80000000}, {0x11,0}, {0x100,0}, {8,0x4520}, {0xa,0x4510}, {9,0x4514},
        {0x180,0xeaaae5a0}, {0x181,0xe1a1ebab}, {0x182,0xa2e0a581},
        {0x183,0xecac82e2}, {0x184,0x0020edad}
    };
    static const uint32_t cfg[][2] = {
        {GEN7_GMU_CM3_FW_INIT_RESULT,0}, {GEN7_GMU_CM3_BOOT_CONFIG,2},
        {GEN7_GMU_HFI_QTBL_INFO,1}, {GEN7_GMU_CM3_CFG,0x4052},
        {GEN7_GMU_GENERAL_10,0x07030200}, {GEN7_GMU_GENERAL_9,0},
        {GEN7_GMU_AHB_FENCE_RANGE_0,0x80c808a0}, {GEN7_GMU_SYS_BUS_CONFIG,1},
        {GEN7_GMU_ICACHE_CONFIG,1}, {GEN7_GMU_DCACHE_CONFIG,1}
    };
    if (!alive(e) || !expect(e,GEN7_GMU_CM3_SYSRESET,UINT32_MAX,1)) return 0;
    for (unsigned i = 0; i < LENGTH(setup); i++)
        if (!program(e,RSC_CTRL,setup[i][0],setup[i][1])) return 0;
    if (!program(e,PDC_CTRL,GEN7_PDC_GPU_SEQ_START_ADDR,0) ||
        !program(e,PDC_CTRL,GEN7_PDC_GPU_ENABLE_PDC,0x80000001) ||
        !wr(e,GEN7_GPU_GMU_CX_GMU_CX_FALNEXT_INTF,1) ||
        !wr(e,GEN7_GPU_GMU_CX_GMU_CX_FAL_INTF,1) ||
        !wr(e,0x27800 + GEN7_GPU_CX_MISC_TCM_RET_CNTL,1)) return 0;
    for (unsigned i = 0; i < 4; i++) {
        if (i == 1) continue;
        const struct a730_block *b = &e->fw->copy[i];
        uint32_t at = i ? GEN7_GMU_CM3_DTCM_START + (b->va-0x10004000)/4 :
                          GEN7_GMU_CM3_ITCM_START;
        for (unsigned j = 0; j < b->bytes; j += 4) {
            const uint8_t *p = b->data + j;
            uint32_t v = p[0] | (p[1]<<8) | (p[2]<<16) | ((uint32_t)p[3]<<24);
            if (!wr(e, at+j/4, v)) return 0;
        }
    }
    flush_io();
    uint32_t core_version;
    if (!rd(e,GEN7_GMU_CM3_DTCM_START+0xff8,&core_version) ||
        core_version != e->fw->gmu_version) return stop(e,IMAGE_FAIL);
    for (unsigned i = 0; i < LENGTH(cfg); i++)
        if (!wr(e,cfg[i][0],cfg[i][1])) return 0;
    if (!wr(e,GEN7_GBIF_HALT,0) || !expect(e,GEN7_GBIF_HALT,UINT32_MAX,0) ||
        !wr(e,GEN7_GMU_HFI_QTBL_ADDR,a730_layout[HFI].va) ||
        !wr(e,GEN7_GMU_GENERAL_8,a730_layout[LOGBUF].va | 3)) return 0;
    flush_io();
    if (!alive(e) || !wr(e,GEN7_GMU_CM3_SYSRESET,0)) return 0;
    flush_io();
    if (!poll_reg(e,GEN7_GMU_CM3_FW_INIT_RESULT,0x1ff,0x100)) return 0;
    e->a->phase = HFI_LINK;
    if (!wr(e,GEN7_GMU_HFI_CTRL_INIT,1)) return 0;
    flush_io();
    return poll_reg(e,GEN7_GMU_HFI_CTRL_STATUS,1,1);
}

static int handshake(struct engine *e)
{
    struct a730_attempt *a = e->a;
    enum a730_event event = A730_HFI_UP;
    for (unsigned i = 0; i < 60000; i++) {
        uint32_t status;
        if (!alive(e) || !tick(e) || !rd(e,GEN7_GMU_CM3_FW_INIT_RESULT,&status)) return 0;
        if ((status & 0xfff) != 0x100) return stop(e, HW_FAULT);
        if (event == A730_POLL) {
            if (!rd(e, GEN7_GMU_GMU2HOST_INTR_INFO, &status)) return 0;
            if ((status & 1) && !wr(e, GEN7_GMU_GMU2HOST_INTR_CLR, 1)) return 0;
            flush_io();
        }
        enum a730_action action = a730_advance_boot(&a->boot,event,a->last_us);
        a->accepted = a->boot.accepted;
        event = A730_POLL;
        switch (action) {
        case A730_RING:
            flush_io();
            if (!wr(e,GEN7_GMU_HOST2GMU_INTR_SET,1)) return 0;
            flush_io();
            break;
        case A730_WAIT:
            if (!pause_us(e,100)) return 0;
            break;
        case A730_NEED_HOLD:
            a->phase = HOLD;
            if (!wr(e,GEN7_GMU_GMU2HOST_INTR_CLR,1u<<31) ||
                !expect(e,GEN7_GMU_GMU2HOST_INTR_INFO,1u<<31,0) ||
                !wr(e,GEN7_GMU_HOST2GMU_INTR_SET,1u<<30) ||
                !poll_reg(e,GEN7_GMU_GMU2HOST_INTR_INFO,1u<<31,1u<<31) ||
                !wr(e,GEN7_GMU_GMU2HOST_INTR_CLR,1u<<31)) return 0;
            event = A730_GPU_HELD;
            break;
        case A730_ACKED:
            a->phase = GX;
            // Recheck after a separate sample. A transient zero during
            // the CX/GX transition must not authorize the first CP write.
            return poll_reg(e,GEN7_GMU_GFX_PWR_CLK_STATUS,3,0) &&
                   pause_us(e,10) && alive(e) &&
                   expect(e,GEN7_GMU_GFX_PWR_CLK_STATUS,3,0) &&
                   expect(e,GEN7_GMU_HFI_CTRL_STATUS,1,1) &&
                   expect(e,GEN7_GMU_CM3_FW_INIT_RESULT,0xfff,0x100);
        default:
            return stop(e,a->boot.reason == BOOT_TIME ? TIMEOUT : HFI_FAIL);
        }
    }
    return stop(e, TIMEOUT);
}

// DMA destinations are uncached ARM64 mappings. Keep accesses naturally
// aligned even when the firmware view starts partway into a file.
static void upload(uint8_t *dst, const uint8_t *src, size_t n)
{
    volatile uint32_t *words = (volatile uint32_t *)dst;
    for (size_t i = 0; i < n; i += 4)
        words[i/4] = src[i] | (src[i+1] << 8) | (src[i+2] << 16) |
                     ((uint32_t)src[i+3] << 24);
}

enum a730_failure a730_run(struct a730_attempt *a, const struct a730_io *ops,
    const struct a730_memory *m, const struct a730_fw *fw, const uint8_t *db,
    size_t bytes, uint32_t seq)
{
    if (!a || a->phase != NEW) return REUSED;
    *a = (struct a730_attempt){.phase = INPUT};
    struct engine state = {a,m,ops,fw}, *e = &state;
    if (!ops || !ops->read || !ops->write || !ops->now || !ops->delay ||
        !ops->parents || !ops->bind || !ops->healthy || !ops->zap ||
        !seq || bytes != A730_DB_BYTES || !inputs(e,db))
        return a->fault = BAD_INPUT;
    a->tag = seq ^ 0x07300302u;
    a->seq = seq;
    if (!a->tag || a->tag == UINT32_MAX) return a->fault = BAD_INPUT;
    if (!a730_power_tables(0x07030002,db,bytes,&a->boot.tables)) return a->fault = BAD_DB;
    // Finish staging all mappings before making any stream live.
    for (unsigned j = 0; j < NBUF; j++) {
        volatile uint64_t *p = (volatile uint64_t *)m->buf[j].cpu;
        for (size_t i = 0; i < m->buf[j].bytes/8; ++i) p[i] = 0;
    }
    upload(m->buf[CACHE].cpu,fw->copy[1].data,fw->copy[1].bytes);
    upload(m->buf[SQE_CODE].cpu,fw->sqe.p,fw->sqe.len);
    struct a730_hfi q;
    if (!a730_hfi_init(&q,(uint32_t *)m->buf[HFI].cpu,m->buf[HFI].bytes,a730_layout[HFI].va) ||
        a730_prepare_boot(&a->boot,&q,0x07030002,db,bytes) != A730_PREPARED)
        return a->fault = HFI_FAIL;
    flush_io();
    a->phase = POWER;
    if (!start_cx(e)) return a->fault;
    a->phase = DMA;
    if (!ops->bind(ops->cookie,m)) return a->fault = DMA_FAIL;
    if (!alive(e)) return a->fault;
    a->phase = CM3;
    if (!start_cm3(e)) return a->fault;
    a->phase = VOTES;
    if (!handshake(e) || !a730_first_cp(e) || !alive(e)) return a->fault;
    // KGSL adreno_gen7_gmu.c:618-635,2349-2355. Release oob_gpu as
    // soon as the image fence drains. No indefinite boost until D0Exit.
    if (!wr(e,GEN7_GMU_HOST2GMU_INTR_SET,1u<<31)) return a->fault;
    flush_io();
    if (!gmu_quiet(e)) return a->fault;
    a->phase = COMPLETE;
    return PASS;
}
