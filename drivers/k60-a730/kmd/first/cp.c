// SPDX-License-Identifier: GPL-2.0-only
// KGSL 9ae3998 adreno_gen7.c:253-325,1168-1191,1258-1341.
// SM8475 register data and restore list: UniXNU-mondrian 76552b8,
// PongAdrenoCp.cpp:75-91,142-153,213-267,352-389; submit/NativeAdrenoRing.cpp:12-23,120-133.
// Unlike SharkyWoA Adreno740-KMD 81469ff hw.c:2143-2169, the first two
// doorbells must drain without a normal-memory timestamp on this target.
#include "internal.h"

static int pairs(struct engine *e, const uint32_t values[][2], unsigned count)
{
    for (unsigned i = 0; i < count; i++)
        if (!wr(e,values[i][0],values[i][1])) return 0;
    return 1;
}
static int address(struct engine *e, uint32_t lo, uint64_t value)
{
    return wr(e,lo,(uint32_t)value) && wr(e,lo+1,(uint32_t)(value >> 32));
}
static int good(struct engine *e)
{
    uint32_t cp, irq;
    if (!alive(e) || !rd(e, GEN7_RBBM_INT_0_STATUS, &irq) ||
        !rd(e, GEN7_CP_HW_FAULT, &cp)) return 0;
    return ((!cp && !(irq & 0x33c082c2)) || stop(e, HW_FAULT));
}

static int configure(struct engine *e)
{
    // 730v3, 2 MiB GMEM, bank bit 16. No A740 GMEM range, preemption,
    // IFPC or interrupt delivery. Keep firmware security policy intact.
    static const uint32_t base[][2] = {
        {GEN7_RBBM_INT_0_MASK,0}, {GEN7_UCHE_GBIF_GX_CONFIG,0x10240e0},
        {GEN7_RBBM_PERFCTR_GPU_BUSY_MASKED,UINT32_MAX},
        {GEN7_UCHE_CACHE_WAYS,0x800000}, {GEN7_UCHE_CMDQ_CONFIG,0x6690e},
        {GEN7_CP_AHB_CNTL,1}, {GEN7_RBBM_PERFCTR_CNTL,1},
        {GEN7_RB_NC_MODE_CNTL,0x816}, {GEN7_TPL1_NC_MODE_CNTL,6},
        {GEN7_SP_NC_MODE_CNTL,0x26}, {GEN7_UCHE_MODE_CNTL,3u<<21},
        {GEN7_RBBM_INTERFACE_HANG_INT_CNTL,0x40cfffff}, {GEN7_UCHE_CLIENT_PF,0x81}
    };
    static const uint32_t pipe[][2] = {
        {GEN7_CP_PROTECT_CNTL,11},
        {GEN7_CP_APERTURE_CNTL_HOST,0x1000}, {GEN7_GRAS_NC_MODE_CNTL,0x60},
        {GEN7_CP_APERTURE_CNTL_HOST,0x2000}, {GEN7_GRAS_NC_MODE_CNTL,0x60},
        {GEN7_CP_APERTURE_CNTL_HOST,0}, {GEN7_RBBM_NC_MODE_CNTL,1}
    };
    static const uint32_t engines[][2] = {
        {GEN7_CP_APRIV_CNTL,0x6f}, {GEN7_CP_BV_APRIV_CNTL,15},
        {GEN7_CP_LPAC_APRIV_CNTL,15}, {GEN7_CP_CHICKEN_DBG,1},
        {GEN7_CP_BV_CHICKEN_DBG,1}, {GEN7_CP_LPAC_CHICKEN_DBG,1},
        {GEN7_GPU_GMU_AO_GMU_CGC_MODE_CNTL,0x20000},
        {GEN7_GPU_GMU_AO_GMU_CGC_DELAY_CNTL,0x10111},
        {GEN7_GPU_GMU_AO_GMU_CGC_HYST_CNTL,0x5555}
    };
    uint32_t eco;
    if (!good(e) || !wr(e,GEN7_GBIF_HALT,0) || !wr(e,GEN7_RBBM_GBIF_HALT,0) ||
        !expect(e,GEN7_GBIF_HALT,UINT32_MAX,0) || !expect(e,GEN7_RBBM_GBIF_HALT,UINT32_MAX,0) ||
        !pairs(e,PongCpGbif,LENGTH(PongCpGbif)) ||
        !address(e,GEN7_UCHE_TRAP_BASE_LO,0x1fffffffff000ULL) ||
        !address(e,GEN7_UCHE_WRITE_THRU_BASE_LO,0x1fffffffff000ULL) ||
        !pairs(e,base,LENGTH(base)) || !rd(e,GEN7_RB_CMP_DBG_ECO_CNTL,&eco) ||
        !wr(e,GEN7_RB_CMP_DBG_ECO_CNTL,eco | (1u<<11)) ||
        !pairs(e,pipe,LENGTH(pipe)) || !pairs(e,PongCpProtect,LENGTH(PongCpProtect)) ||
        !pairs(e,engines,LENGTH(engines)) || !pairs(e,PongCpHwcg,LENGTH(PongCpHwcg)) ||
        !wr(e,GEN7_RBBM_CLOCK_CNTL,0x8aa8aa82) ||
        !expect(e,GEN7_RBBM_CLOCK_CNTL,UINT32_MAX,0x8aa8aa82)) return 0;

    // 16-byte spinlock header, static pairs, one PIPE_NONE triplet.
    _Static_assert(LENGTH(PongCpRestore) == 17, "check Gen7 restore length");
    volatile uint32_t *p = (volatile uint32_t *)e->memory->buf[RESTORE].cpu;
    p[3] = (uint32_t)(LENGTH(PongCpRestore) << 8) | 0x10000;
    unsigned at = 4;
    for (unsigned i = 0; i < LENGTH(PongCpRestore); i++) {
        uint32_t val;
        if (!rd(e,PongCpRestore[i],&val)) return 0;
        p[at++] = PongCpRestore[i];
        p[at++] = val;
    }
    p[at++] = 0;
    p[at++] = GEN7_RBBM_PERFCTR_CNTL;
    p[at] = 1;
    flush_io();
    return good(e) && expect(e,GEN7_CP_RB_RPTR,UINT32_MAX,0) &&
        expect(e,GEN7_CP_RB_WPTR,UINT32_MAX,0) &&
        address(e,GEN7_CP_RB_RPTR_ADDR_LO,a730_layout[SHADOW].va) &&
        address(e,GEN7_CP_BV_RB_RPTR_ADDR_LO,a730_layout[SHADOW].va+8) &&
        // log2(32768/8) | log2(32/8)<<8
        wr(e,GEN7_CP_RB_CNTL,0x20c) && address(e,GEN7_CP_RB_BASE,a730_layout[RING].va) &&
        address(e,GEN7_CP_SQE_INSTR_BASE_LO,a730_layout[SQE_CODE].va) &&
        expect(e,GEN7_CP_SQE_INSTR_BASE_LO,UINT32_MAX,a730_layout[SQE_CODE].va) &&
        expect(e,GEN7_CP_SQE_INSTR_BASE_HI,UINT32_MAX,0) && wr(e,GEN7_CP_SQE_CNTL,1);
}

static uint32_t odd(uint32_t n)
{
    return 1u ^ (uint32_t)__builtin_parity(n);
}
static uint32_t type7(uint32_t op, uint32_t n)
{
    return 0x70000000 | (op << 16) | (odd(op) << 23) | n | (odd(n) << 15);
}

// One cold, empty 32 KiB ring, three boot groups plus the fixed R2D probe.
// Wait for an unambiguous write pointer and RPTR plus idle before advancing.
static int submit(struct engine *e, const uint32_t *v, uint32_t n, int final)
{
    struct a730_attempt *a = e->a;
    volatile uint32_t *ring = (volatile uint32_t *)e->memory->buf[RING].cpu;
    volatile uint32_t *shadow = (volatile uint32_t *)e->memory->buf[SHADOW].cpu;
    volatile uint32_t *scratch = (volatile uint32_t *)e->memory->buf[SCRATCH].cpu;
    if (n > 11 || a->wptr > 12 || a->wptr != a->rptr ||
        !good(e) || !expect(e,GEN7_CP_RB_WPTR,UINT32_MAX,a->wptr)) return stop(e, STALE);
    if (shadow[1] || scratch[0]) return stop(e, STALE);
    for (unsigned i = 0; i < n; i++) ring[a->wptr + i] = v[i];
    flush_io();
    a->wptr += n;
    if (!wr(e,GEN7_CP_RB_WPTR,a->wptr)) return 0;
    flush_io();
    if (!expect(e,GEN7_GMU_AHB_FENCE_STATUS,1,0) ||
        !expect(e,GEN7_CP_RB_WPTR,UINT32_MAX,a->wptr) || !tick(e)) return 0;
    uint64_t start = a->last_us;
    for (unsigned count = 0; count < 20000; ++count) {
        uint32_t status;
        if (!tick(e) || !good(e) || !rd(e,GEN7_CP_RB_RPTR,&a->rptr) ||
            !rd(e,GEN7_RBBM_STATUS,&status)) return 0;
        if (a->last_us - start >= (final ? 500000u : 2000000u)) break;
        if (a->rptr > a->wptr) return stop(e, STALE);
        if (a->rptr == a->wptr && !(status & (1u<<23))) {
            if (!final) return 1;
            flush_io();
            a->fence = shadow[1];
            flush_io();
            a->scratch = scratch[0];
            if (a->fence && a->fence != a->seq) return stop(e, STALE);
            if (a->fence == a->seq)
                return a->scratch == a->tag ? good(e) : stop(e,BAD_RESULT);
        }
        if (!pause_us(e,100)) return 0;
    }
    return stop(e,TIMEOUT);
}

#include "offscreen.inc"

int a730_first_cp(struct engine *e)
{
    struct a730_attempt *a = e->a;
    a->phase = CONFIG;
    if (!configure(e)) return 0;
    a->phase = ME_INIT;
    const uint32_t init[] = {type7(0x17,1),1u<<27,type7(0x48,7),
        0x94b,3,0x20000000,2,a730_layout[RESTORE].va,0,1u<<31};
    if (!submit(e,init,LENGTH(init),0)) return 0;
    a->phase = ZAP;
    if (!alive(e) || !e->io->zap(e->io->cookie,e->fw)) return stop(e,ZAP_FAIL);
    a->phase = SWITCH_MODE;
    const uint32_t transition[] = {type7(0x66,1),0};
    if (!submit(e,transition,LENGTH(transition),0)) return 0;
    a->phase = WRITE_FENCE;
    const uint32_t reg = 0x885; // CP_SCRATCH_REG[2], not the DMA scratch page.
    const uint32_t probe[] = {
        type7(0x3d,3),a730_layout[SCRATCH].va,0,a->tag,
        0x40000001 | (reg<<8) | (odd(reg)<<27),a->seq,
        type7(0x46,4),0x88000031,a730_layout[SHADOW].va+4,0,a->seq
    };
    return submit(e,probe,LENGTH(probe),1) && offscreen(e);
}
