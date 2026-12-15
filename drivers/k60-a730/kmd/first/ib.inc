// SPDX-License-Identifier: GPL-2.0-only
// One serialized, short-lived render context per request. The power queue
// owns the adapter until readback or quarantine. No CPU or GPU pointer
// comes from the caller. See Mesa adreno_pm4.xml:268 and tu_clear_blit.cc.
#include "internal.h"
enum { IB_COMMAND, IB_IMAGE, IB_FENCE, IB_ROOT, IB_COUNT };
struct a730_bo {
    volatile uint32_t *cpu;
    uint64_t pa;
    uint32_t va,bytes;
};
struct a730_job {
    struct a730_bo bo[IB_COUNT];
    struct k60_domain domain;
    uint32_t serial,pitch;
};
static void release_job(struct a730_windows *w)
{
    struct a730_job *j=w->retained;
    if (!j) return;
    for (unsigned i=0;i<IB_COUNT;i++)
        release_nc((void *)j->bo[i].cpu,j->bo[i].bytes);
    ExFreePoolWithTag(j,0x30333741);
    w->retained=NULL;
}
static int bo_new(struct a730_windows *w,unsigned index,uint32_t size,unsigned access,
                  ArmSmmu4KRange *ranges)
{
    struct a730_job *j=w->retained;
    if (!size || size>(index==IB_IMAGE?0x30000:0x12000) || index>=IB_COUNT) return 0;
    struct a730_bo *b=&j->bo[index];
    if (b->cpu) return 0;
    b->bytes=(size+4095)&~4095u;
    b->cpu=alloc_nc(b->bytes,&b->pa,36);
    if (!b->cpu || !k60_dma_valid(&w->lease,b->pa,b->bytes)) return 0;
    for (unsigned i=0;i<index;i++) {
        const struct a730_bo *a=&j->bo[i];
        if (a->pa<b->pa+b->bytes && b->pa<a->pa+a->bytes) return 0;
    }
    for (unsigned i=0;i<b->bytes/4;i++) b->cpu[i]=0;
    if (index==IB_ROOT) return 1;
    // Guard page between mappings. Rotate the 2 MiB window on each job.
    b->va=index ? j->bo[index-1].va+j->bo[index-1].bytes+4096 :
                  0x40000000u+((j->serial&255u)<<21);
    ranges[index]=(ArmSmmu4KRange){b->va,b->pa,b->bytes,access,0,2};
    return 1;
}

static int validate_ib(const struct k60_ib *q)
{
    static const uint32_t setup[10]={
        0x488c0101,0,0x408c0001,0xf03080,0x48840001,0xf03080,
        0x48b2d201,0x20000000,0x40a9bf01,0xf180};
    if (!q || q->abi!=K60_IB_ABI || !q->width || !q->height ||
        q->width>K60_MAX_SIDE || q->height>K60_MAX_SIDE ||
        q->words<26 || q->words>K60_IB_DWORDS || (q->words-10)%16) return 0;
    for (unsigned i=0;i<10;i++) if (q->pm4[i]!=setup[i]) return 0;
    for (unsigned i=q->words;i<K60_IB_DWORDS;i++) if (q->pm4[i]) return 0;
    for (unsigned i=10;i<q->words;i+=16) {
        const uint32_t *p=&q->pm4[i];
        unsigned x=p[6]&65535,y=p[6]>>16,r=p[7]&65535,b=p[7]>>16;
        if (p[0]!=0x488c2c04 || (p[1]|p[2]|p[3]|p[4])>255 ||
            p[5]!=0x48840502 || x>r || y>b || r>=q->width || b>=q->height ||
            (i==10 && (x || y || r+1!=q->width || b+1!=q->height)) ||
            p[8]!=0x408c1704 || p[9]!=0x30 || p[10] || p[11] ||
            p[12]!=(q->width+15)/16 || p[13]!=0x702c0001 || p[14]!=3 ||
            p[15]!=0x70268000) return 0;
    }
    return 1;
}
static int ib_check(struct engine *e)
{
    uint32_t cp,irq;
    return alive(e) && rd(e,GEN7_CP_HW_FAULT,&cp) && !cp &&
           rd(e,GEN7_RBBM_INT_0_STATUS,&irq) && !(irq&0x33c082c2) &&
           expect(e,GEN7_GMU_AHB_FENCE_STATUS,1,0);
}
static int ib_hold(struct engine *e)
{
    if (!wr(e,GEN7_GMU_GMU2HOST_INTR_CLR,1u<<31) ||
        !expect(e,GEN7_GMU_GMU2HOST_INTR_INFO,1u<<31,0) ||
        !wr(e,GEN7_GMU_HOST2GMU_INTR_SET,1u<<30)) return 0;
    for (unsigned i=0;i<500;i++) {
        uint32_t val;
        if (!rd(e,GEN7_GMU_GMU2HOST_INTR_INFO,&val)) return 0;
        if (val&(1u<<31)) return wr(e,GEN7_GMU_GMU2HOST_INTR_CLR,1u<<31) &&
            ib_check(e) && expect(e,GEN7_CP_RB_RPTR,UINT32_MAX,e->a->wptr) &&
            expect(e,GEN7_CP_RB_WPTR,UINT32_MAX,e->a->wptr) &&
            expect(e,GEN7_RBBM_STATUS,1u<<23,0);
        if (!pause_us(e,100)) return 0;
    }
    return stop(e,TIMEOUT);
}
static uint32_t packet(unsigned op,unsigned n)
{
    return 0x70000000u|(op<<16)|((1u^__builtin_parity(op))<<23)|
           ((1u^__builtin_parity(n))<<15)|n;
}
static int ib_run(struct engine *e,struct a730_job *j,uint32_t count)
{
    struct a730_attempt *a=e->a;
    volatile uint32_t *ring=(volatile uint32_t *)e->memory->buf[RING].cpu;
    volatile uint32_t *fence=j->bo[IB_FENCE].cpu;
    unsigned pos=a->wptr;
    if (*fence || !ib_check(e) || !tick(e)) return 0;
    uint64_t start=a->last_us;
    // ib_hold verified that RPTR == WPTR and the core is idle.
    unsigned capacity=e->memory->buf[RING].bytes/4;
    if (capacity!=8192 || pos>=capacity) return 0;
    if (capacity-pos<=12) {
        unsigned tail=capacity-pos;
        if (tail<2) return 0;
        ring[pos++]=packet(0x10,tail-1);
        while (pos<capacity) ring[pos++]=0;
        pos=0;
    }
    ring[pos++]=packet(0x3f,3); // CP_INDIRECT_BUFFER_PFE
    ring[pos++]=j->bo[IB_COMMAND].va;
    ring[pos++]=0;
    ring[pos++]=count;
    ring[pos++]=packet(0x46,1);
    ring[pos++]=33;
    ring[pos++]=packet(0x26,0);
    ring[pos++]=packet(0x46,4);
    ring[pos++]=0x08000031;
    ring[pos++]=j->bo[IB_FENCE].va;
    ring[pos++]=0;
    ring[pos++]=j->serial;
    flush_io();
    if (*fence || !wr(e,GEN7_CP_RB_WPTR,pos)) return 0;
    unsigned old=a->wptr;
    a->wptr=pos;
    for (unsigned i=0;i<5000;i++) {
        uint32_t status;
        if (!tick(e) || !ib_check(e) || !rd(e,GEN7_CP_RB_RPTR,&a->rptr) ||
            !rd(e,GEN7_RBBM_STATUS,&status)) return 0;
        if (a->last_us-start>=500000) break;
        flush_io();
        uint32_t seen=*fence;
        if (a->rptr>=capacity ||
            (old<=pos ? (a->rptr<old || a->rptr>pos) : (a->rptr<old && a->rptr>pos)) ||
            (seen && seen!=j->serial)) return stop(e,STALE);
        if (seen && a->rptr==pos && !(status&(1u<<23)))
            return expect(e,GEN7_CP_RB_WPTR,UINT32_MAX,pos) && ib_check(e);
        if (!pause_us(e,100)) return 0;
    }
    return stop(e,TIMEOUT);
}
static int ib_read(struct a730_job *j,const struct k60_ib *q,struct k60_pixels *out)
{
    const struct a730_bo *b=&j->bo[IB_IMAGE];
    unsigned pitch=j->pitch/4;
    flush_io();
    for (unsigned i=0;i<b->bytes/4;i++) {
        unsigned x=i%pitch, y=i/pitch;
        uint32_t actual=b->cpu[i];
        if (x>=q->width || y>=q->height) {
            if (actual!=(0x4bad0000u^i)) return 0;
            continue;
        }
        uint32_t expected=0;
        for (unsigned k=10;k<q->words;k+=16) {
            const uint32_t *p=q->pm4+k;
            if (x>=(p[6]&65535) && y>=(p[6]>>16) && x<=(p[7]&65535) && y<=(p[7]>>16))
                expected=p[1]|(p[2]<<8)|(p[3]<<16)|(p[4]<<24);
        }
        if (actual!=expected) return 0;
        out->rgba[y*q->width+x]=actual;
    }
    return j->bo[IB_FENCE].cpu[0]==j->serial;
}

static NTSTATUS dispatch_job(struct a730_windows *w,ArmSmmu4KRange *ranges,
                             unsigned n,unsigned words)
{
    struct a730_job *j=w->retained;
    if (!k60_context_build(&w->mmu,&j->domain,(uint64_t *)j->bo[IB_ROOT].cpu,
                           j->bo[IB_ROOT].pa,ranges,n)) {
        release_job(w);
        return STATUS_INVALID_ADDRESS;
    }
    const struct a730_io ops={w,read_word,write_word,time_us,delay_us,powered,attach,check,authenticate};
    struct engine engine={&w->attempt,&w->mem,&ops,NULL};
    struct k60_domain *boot=&w->mmu.dom[GPU_DOMAIN];
    if (!ib_hold(&engine) || !k60_context_swap(&w->mmu,boot,&j->domain) ||
        !ib_run(&engine,j,words) || !k60_smmu_observe(&w->mmu,1) ||
        !k60_context_swap(&w->mmu,&j->domain,boot) ||
        !wr(&engine,GEN7_GMU_HOST2GMU_INTR_SET,1u<<31) || !gmu_quiet(&engine)) {
        // No unpin, no second attempt after an ambiguous TTBR/doorbell.
        stop(&engine,HW_FAULT);
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    return STATUS_SUCCESS;
}

NTSTATUS A730SubmitIB(struct a730_windows *w,const struct k60_ib *q,struct k60_pixels *out)
{
    if (!w || !out || !validate_ib(q)) return STATUS_INVALID_PARAMETER;
    out->abi=0;
    if (!w->used || w->released || w->retained || !w->auth.ready ||
        w->attempt.phase!=COMPLETE || w->attempt.fault || !powered(w) ||
        !k60_smmu_observe(&w->mmu,1)) return STATUS_DEVICE_NOT_READY;
    // Avoid wrapping across an unread packet. A cold generation owns one ring.
    if (w->attempt.wptr>=w->mem.buf[RING].bytes/4-12 || w->job_serial==UINT32_MAX)
        return STATUS_INSUFFICIENT_RESOURCES;
    struct a730_job *j=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*j),0x30333741);
    if (!j) return STATUS_INSUFFICIENT_RESOURCES;
    w->retained=j;
    j->serial=++w->job_serial;
    j->pitch=(q->width*4+63)&~63u;
    ArmSmmu4KRange ranges[3];
    if (!bo_new(w,IB_COMMAND,4*q->words,READ_GPU|FETCH_GPU,ranges) ||
        !bo_new(w,IB_IMAGE,j->pitch*q->height+64,READ_GPU|WRITE_GPU,ranges) ||
        !bo_new(w,IB_FENCE,4096,READ_GPU|WRITE_GPU,ranges) ||
        !bo_new(w,IB_ROOT,4096*K60_TABLE_PAGES,0,ranges)) {
        release_job(w);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    volatile uint32_t *cmd=j->bo[IB_COMMAND].cpu;
    for (unsigned i=0;i<q->words;i++) cmd[i]=q->pm4[i];
    for (unsigned i=20;i<q->words;i+=16) cmd[i]=j->bo[IB_IMAGE].va;
    for (unsigned i=0;i<j->bo[IB_IMAGE].bytes/4;i++) j->bo[IB_IMAGE].cpu[i]=0x4bad0000u^i;
    NTSTATUS st=dispatch_job(w,ranges,3,q->words);
    if (st!=STATUS_SUCCESS) return st;
    int valid=ib_read(j,q,out) && powered(w);
    if (valid) {
        out->width=q->width;
        out->height=q->height;
        out->fence=j->serial;
        out->abi=K60_IB_ABI;
    } else if (w->attempt.fault==PASS) w->attempt.fault=BAD_RESULT;
    release_job(w);
    return valid?STATUS_SUCCESS:STATUS_DATA_ERROR;
}
