// SPDX-License-Identifier: GPL-2.0-only
#pragma once
// Private parent-stack contract. Never translate user requests into these calls.
// Every operation is bounded, returns zero only on success, and checks the
// generation. Claim atomically reserves DDR, SCM, PAS13, banks 0/1, ASIDs
// 1/2, slots 0..5, GCC/RSC and the cold GPU. Release is the final operation.
static const GUID K60_PLATFORM_V1 =
    {0x10e4ee2c,0xd3ad,0x4fc3,{0x8a,0x9d,0xa7,0xb6,0x7c,0x73,0x08,0x01}};
enum k60_op {
    CLAIM=1, MASK_IRQ, CHECK_IRQ, LIVE, PUBLISH, QUIESCE, PERMIT_READ,
    PERMIT_WRITE, WAIT_ACK, HARD_RESET, DRAIN, REVOKE_ROUTES, SYNC_TLB,
    RESTORE_VOTES, RELEASE_IRQ, DROP
};
// MASK_IRQ synchronously owns an exclusive level interrupt, disables delivery
// and synchronizes pending handlers. CHECK_IRQ rechecks that reservation.
// QUIESCE stops submissions, waits for RPMh and prepares AHB fences. Return
// 1 for safe CX register access, 2 only if already isolated by hardware.
// HARD_RESET holds both masters in reset. DRAIN returns this generation
// only after interconnect completion. REVOKE_ROUTES blocks all six streams.
// SYNC_TLB includes bank disable and completion. No implicit fallback.
struct k60_platform {
    INTERFACE header;
    int (*op)(void *,uint32_t generation,uint32_t op,uint64_t key,uint64_t value,uint32_t *out);
    int (*scm)(void *,uint32_t,uint32_t,uint32_t,const uint64_t *,int32_t *,int64_t *);
};
struct k60_cycle {
    struct k60_platform bus;
    uint32_t epoch,held,phase,dirty,closing,drained,failed;
    uint64_t metadata;
    volatile ULONG *core,*gmu;
    uint32_t vectors[3];
};
static const uint32_t lines[3]={332,336,337};
static int operation(struct k60_cycle *c,uint32_t op,uint64_t key,uint64_t v,uint32_t *out)
{
    uint32_t ignored=0;
    if (!c->epoch || !c->bus.op) return 0;
    int ok=!c->bus.op(c->bus.header.Context,c->epoch,op,key,v,out?out:&ignored);
    if (!ok && !c->failed) c->failed=op;
    return ok;
}
static int masked(struct k60_cycle *c)
{
    if (c->held!=7) return 0;
    for (unsigned i=0;i<3;i++)
        if (!operation(c,CHECK_IRQ,lines[i],c->vectors[i],NULL)) return 0;
    return 1;
}
static int locked_Drop(struct k60_cycle *c)
{
    if (!c->epoch || !c->drained) return 0;
    for (unsigned i=3;i--;) if (c->held&(1u<<i)) {
        if (!operation(c,RELEASE_IRQ,lines[i],c->vectors[i],NULL)) return 0;
        c->held&=~(1u<<i);
    }
    if (!operation(c,DROP,0,0,NULL)) return 0;
    c->epoch=0;
    return 1;
}
static int locked_Claim(struct k60_cycle *c,uint32_t generation)
{
    if (!generation || c->failed || c->epoch || c->closing || c->drained || !c->bus.scm) return 0;
    for (unsigned i=0;i<3;i++) {
        if (!c->vectors[i]) return 0;
        for (unsigned j=0;j<i;j++) if (c->vectors[i]==c->vectors[j]) return 0;
    }
    // The local PnP counter can repeat after re-enumeration. The parent
    // must issue a nonzero token unique across leases, including restarts.
    uint32_t token=0;
    c->epoch=generation;
    if (!operation(c,CLAIM,13,BOARD_ZAP_PA,&token)) { c->epoch=0; return 0; }
    if (!token || token==generation) { c->closing=1; return 0; }
    c->epoch=token;
    for (unsigned i=0;i<3;i++) {
        if (!operation(c,MASK_IRQ,lines[i],c->vectors[i],NULL)) break;
        c->held|=1u<<i;
    }
    if (masked(c)) return 1;
    c->drained=1; // no grant issued and no client MMIO
    locked_Drop(c);
    return 0;
}
static int valid_cycle(struct k60_cycle *c)
{
    return !c->closing && !c->failed && !c->drained && c->held==7 &&
           operation(c,LIVE,0,0,NULL);
}
static int locked_Publish(struct k60_cycle *c,const PongZapMemory *m,size_t n)
{
    if (!valid_cycle(c) || !m || !m->cpu || !m->physical || (m->physical&4095) ||
        !n || n>m->bytes || !masked(c)) return 1;
    if (c->phase==0) {
        if (n!=4096 || m->bytes!=4096 || m->physical>=(1ULL<<36) ||
            (m->physical>=BOARD_ZAP_PA && m->physical<BOARD_ZAP_PA+BOARD_ZAP_LEN)) return 1;
        c->metadata=m->physical;
    } else if (c->phase!=3 || m->physical!=BOARD_ZAP_PA ||
               m->bytes!=BOARD_ZAP_LEN || n>4096) return 1;
    __asm__ volatile("dsb sy" ::: "memory");
    if (!operation(c,PUBLISH,m->physical,n,NULL)) return 1;
    c->phase++;
    return 0;
}
static int locked_Secure(struct k60_cycle *c,uint32_t fn,uint32_t info,
                                  const uint64_t *a,int32_t *rc,int64_t *result)
{
    if (!a || !rc || !result || !valid_cycle(c) || !masked(c) || a[0]!=13) return 1;
    if (c->phase==1) {
        if (fn!=0x42000201 || info!=130 || a[1]!=c->metadata || a[2]) return 1;
    } else if (c->phase==2) {
        if (fn!=0x42000202 || info!=3 || a[1]!=BOARD_ZAP_PA || a[2]!=4096) return 1;
    } else if (c->phase!=4 || fn!=0x42000205 || info!=1 || a[1] || a[2]) return 1;
    *rc=-1; *result=-1;
    c->dirty=1;
    if (c->bus.scm(c->bus.header.Context,c->epoch,fn,info,a,rc,result) ||
        *rc || *result || !valid_cycle(c)) { c->failed=fn; return 1; }
    c->phase++;
    return 0;
}
static int read_reg(struct k60_cycle *c,unsigned reg,uint32_t *v)
{
    if (!operation(c,PERMIT_READ,reg,0,NULL)) return 0;
    switch (reg) {
    case 0x17: case 0x3c45: case 0x3c46:
        *v=READ_REGISTER_ULONG(c->core+reg); break;
    case 0x1f800: case 0x1f8d0: case 0x1f8ec:
        *v=READ_REGISTER_ULONG(c->gmu+(reg-0x68000/4)); break;
    default: return 0;
    }
    return *v!=UINT32_MAX;
}
static int write_reg(struct k60_cycle *c,unsigned reg,uint32_t v)
{
    if (!operation(c,PERMIT_WRITE,reg,v,NULL)) return 0;
    switch (reg) {
    case 0x16: case 0x3c45: case 0x43:
        WRITE_REGISTER_ULONG(c->core+reg,v); break;
    case 0x1f800:
        WRITE_REGISTER_ULONG(c->gmu+(reg-0x68000/4),v); break;
    default: return 0;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    return 1;
}
static int halt_bus(struct k60_cycle *c,unsigned reg,unsigned mask)
{
    uint32_t v;
    if (!read_reg(c,reg+1,&v) || (v&mask) || !write_reg(c,reg,mask)) return 0;
    for (unsigned i=0;i<1000;i++) {
        if (!read_reg(c,reg+1,&v)) return 0;
        if ((v&mask)==mask) return 1;
        if (!operation(c,WAIT_ACK,100,0,NULL)) return 0;
    }
    return 0;
}
// LineageOS sm8450 490755f gen7_halt_gbif. Require both transitions,
// keep the arbiter halted across reset and never accept a stale ACK.
static int halt_cx(struct k60_cycle *c)
{
    uint32_t req,ack;
    if (!read_reg(c,0x3c45,&req) || req || !read_reg(c,0x3c46,&ack) || (ack&3)) return 0;
    for (uint32_t mask=1;mask<=2;mask++) {
        if (!write_reg(c,0x3c45,mask)) return 0;
        unsigned i;
        for (i=0;i<1000;i++) {
            if (!read_reg(c,0x3c45,&req) || req!=mask ||
                !read_reg(c,0x3c46,&ack) || (ack&3)==3) return 0;
            if ((ack&3)==mask) break;
            if (!operation(c,WAIT_ACK,100,0,NULL)) return 0;
        }
        if (i==1000) return 0;
    }
    return 1;
}
// KGSL adreno_gen7_gmu.c:1109-1190. Word offsets. Never assume a HALT
// ACK proves completion of prior transactions or makes page reuse safe.
static int locked_Recover(struct k60_cycle *c)
{
    uint32_t mode=0,gx,v=0;
    if (c->closing || c->drained || !c->epoch) return 0;
    c->closing=1;
    if (!masked(c) || !operation(c,QUIESCE,0,0,&mode)) return 0;
    if (mode==1) {
        if (!c->core || !c->gmu || !write_reg(c,0x1f800,1) || !read_reg(c,0x1f800,&v) || v!=1 ||
            !read_reg(c,0x1f8d0,&gx)) return 0;
        if (!(gx&3) && !halt_bus(c,0x16,1)) return 0;
        if (!halt_cx(c)) return 0;
        if (!(gx&3)) {
            if (!read_reg(c,0x1f8d0,&gx) || (gx&3) ||
                !read_reg(c,0x1f8ec,&v) || v || !write_reg(c,0x43,1)) return 0;
        }
    } else if (mode!=2) return 0;
    if (c->dirty) {
        const uint64_t args[3]={13,0,0};
        int32_t rc=-1;
        int64_t result=-1;
        if (c->bus.scm(c->bus.header.Context,c->epoch,0x42000206,1,args,&rc,&result)
            || rc || result) return 0;
        c->dirty=0;
    }
    v=0;
    if (!masked(c) || !operation(c,HARD_RESET,0,0,NULL) || !operation(c,DRAIN,0,0,&v) ||
        v!=c->epoch || !operation(c,REVOKE_ROUTES,0x3f,0,NULL) ||
        !operation(c,SYNC_TLB,3,0,NULL) || !masked(c) ||
        !operation(c,RESTORE_VOTES,0,0,NULL)) return 0;
    c->drained=1;
    return 1;
}

// Common to the native and lower-stack transports. Serialize metadata,
// PAS calls, shutdown and release. A colliding recovery cannot free DMA.
static volatile LONG transaction;
__declspec(noinline) int K60Publish(struct k60_cycle *c,const PongZapMemory *m,size_t n)
{
    if (InterlockedCompareExchange(&transaction,1,0)) return 1;
    int rc0=locked_Publish(c,m,n);
    InterlockedExchange(&transaction,0);
    return rc0;
}
__declspec(noinline) int K60Secure(struct k60_cycle *c,uint32_t fn,uint32_t info,const uint64_t *a,int32_t *rc,int64_t *result)
{
    if (InterlockedCompareExchange(&transaction,1,0)) return 1;
    int rc0=locked_Secure(c,fn,info,a,rc,result);
    InterlockedExchange(&transaction,0);
    return rc0;
}
__declspec(noinline) int K60Recover(struct k60_cycle *c)
{
    if (InterlockedCompareExchange(&transaction,1,0)) return 0;
    int rc0=locked_Recover(c);
    InterlockedExchange(&transaction,0);
    return rc0;
}
__declspec(noinline) int K60Drop(struct k60_cycle *c)
{
    if (InterlockedCompareExchange(&transaction,1,0)) return 0;
    int rc0=locked_Drop(c);
    InterlockedExchange(&transaction,0);
    return rc0;
}

__declspec(noinline) int K60Claim(struct k60_cycle *c,uint32_t generation)
{
    if (InterlockedCompareExchange(&transaction,1,0)) return 0;
    int ok=locked_Claim(c,generation);
    InterlockedExchange(&transaction,0);
    return ok;
}
