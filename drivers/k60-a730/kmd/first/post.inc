// SPDX-License-Identifier: GPL-2.0-only
// The desktop encoder emits offsets in two logical windows. Rebuild all
// packets in private BOs. No user VA, caller IOVA or external IB is run.
struct post_batch {
    struct a730_windows *w;
    A730_POST *post;
    A730_COPY copy;
};

static NTSTATUS submit_rows(void *cookie,const UINT32 *p,UINT32 words)
{
    struct post_batch *b=cookie;
    struct a730_windows *w=b->w;
    const A730_SCANOUT *s=&b->post->screen;
    uint64_t pa=b->post->info.PhysicAddress.QuadPart;
    if (!words || words>192 || words%6 || !w->used || w->released ||
        w->retained || !w->auth.ready || w->auth.poisoned ||
        w->attempt.phase!=COMPLETE || w->attempt.fault || !powered(w) ||
        !k60_smmu_observe(&w->mmu,1)) return STATUS_DEVICE_NOT_READY;
    if (w->attempt.wptr>=w->mem.buf[RING].bytes/4-12 || w->job_serial==UINT32_MAX)
        return STATUS_INSUFFICIENT_RESOURCES;
    uint32_t lo=UINT32_MAX,hi=0,total=0;
    for (unsigned i=0;i<words;i+=6) {
        uint32_t off=p[i+2]-(uint32_t)b->copy.src,n=p[i+1];
        if (p[i]!=packet(0x75,5) || p[i+3] || p[i+5] || !n || n>s->width ||
            off%4 || off>s->bytes-4*n || off%s->stride+4*n>4*s->width ||
            p[i+4]!=b->copy.dst+off) return STATUS_INVALID_PARAMETER;
        if (off<lo) lo=off;
        if (off+4*n>hi) hi=off+4*n;
        total+=4*n;
    }
    lo&=~4095u;
    hi=(hi+4095)&~4095u;
    if (hi-lo>0x80000 || !k60_dma_valid(&w->lease,pa+lo,hi-lo))
        return STATUS_INVALID_ADDRESS;
    struct a730_job *j=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*j),0x30333741);
    if (!j) return STATUS_INSUFFICIENT_RESOURCES;
    w->retained=j;
    j->serial=++w->job_serial;
    ArmSmmu4KRange ranges[4];
    if (!bo_new(w,IB_COMMAND,words*4,READ_GPU|FETCH_GPU,ranges) ||
        !bo_new(w,IB_IMAGE,total,READ_GPU,ranges) ||
        !bo_new(w,IB_FENCE,4096,READ_GPU|WRITE_GPU,ranges) ||
        !bo_new(w,IB_ROOT,4096*K60_TABLE_PAGES,0,ranges)) {
        release_job(w);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    for (unsigned i=0;i<IB_COUNT;i++) {
        if (j->bo[i].pa<pa+s->bytes && pa<j->bo[i].pa+j->bo[i].bytes) {
            release_job(w);
            return STATUS_INVALID_ADDRESS;
        }
    }
    uint32_t va=j->bo[IB_COMMAND].va+0x100000;
    ranges[3]=(ArmSmmu4KRange){va,pa+lo,hi-lo,READ_GPU|WRITE_GPU,0,2};
    volatile uint32_t *cmd=j->bo[IB_COMMAND].cpu;
    unsigned pos=0;
    for (unsigned i=0;i<words;i+=6) {
        uint32_t off=p[i+2]-(uint32_t)b->copy.src;
        cmd[i]=packet(0x75,5);
        cmd[i+1]=p[i+1];
        cmd[i+2]=j->bo[IB_IMAGE].va+4*pos;
        cmd[i+3]=cmd[i+5]=0;
        cmd[i+4]=va+(off-lo);
        for (unsigned x=0;x<p[i+1];x++)
            j->bo[IB_IMAGE].cpu[pos++]=b->copy.upload[off/4+x];
    }
    NTSTATUS st=dispatch_job(w,ranges,4,words);
    if (st!=STATUS_SUCCESS) return st;
    flush_io();
    int ok=powered(w) && j->bo[IB_FENCE].cpu[0]==j->serial;
    release_job(w);
    return ok?STATUS_SUCCESS:STATUS_DATA_ERROR;
}

NTSTATUS A730QueuePresent(struct a730_windows *w,A730_POST *a,
    const DXGKARG_PRESENT_DISPLAYONLY *p,volatile UINT32 *upload,SIZE_T bytes)
{
    if (!w || !a || !a->unmap || !a->screen.pixels || a->quarantined ||
        !w->auth.ready || w->auth.poisoned || w->retained ||
        w->attempt.phase!=COMPLETE || w->attempt.fault)
        return STATUS_DEVICE_NOT_READY;
    UINT64 pa=a->info.PhysicAddress.QuadPart;
    if (a->info.Width!=1440 || a->info.Height!=3200 || a->info.Pitch<5760 ||
        a->info.Pitch>16384 || (a->info.Pitch&3) || a->screen.width!=a->info.Width ||
        a->screen.height!=a->info.Height || a->screen.stride!=a->info.Pitch ||
        a->screen.bytes!=3200ULL*a->info.Pitch || (a->screen.bytes&4095) ||
        (pa&4095) || pa<0xb8000000ULL || pa+a->screen.bytes>0xbab00000ULL)
        return STATUS_INVALID_ADDRESS;
    struct post_batch batch={w,a,{upload,bytes,0x10000000,0x20000000,NULL,submit_rows,FALSE}};
    batch.copy.cookie=&batch;
    return A730PostPresent(a,p,&batch.copy);
}
