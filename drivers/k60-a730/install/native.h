// SPDX-License-Identifier: GPL-2.0-only
// Built into K60Board.sys. No user-facing command, raw SMC or MMIO API.
// A firmware lease is mandatory. Existing OEM7 data conveys no ownership.
#pragma once
struct k60_native {
    volatile ULONG *core,*gmu,*rscc,*mmu,*tbu[2];
    UINT32 epoch,held,stage;
    LONG fault;
    UINT32 vectors[3];
    WDFINTERRUPT irq[3];
    LONG online;
    LONG busy;
    UINT32 ticket;
    UINT32 pas;
    UINT64 published;
};
enum { N_IDLE,N_OWNED,N_STOP,N_RESET,N_DRAIN,N_BLOCK,N_SYNC,N_PARK,N_END };
static void fence_io(void) { __asm__ volatile("dsb sy" ::: "memory"); }
static ULONG rr(volatile ULONG *p) { return READ_REGISTER_ULONG(p); }
static void ww(volatile ULONG *p,ULONG v) { WRITE_REGISTER_ULONG(p,v); fence_io(); }
static int wait_bit(volatile ULONG *p,ULONG mask,ULONG expected)
{
    for (unsigned i=0;i<1000;i++) {
        ULONG v=rr(p);
        if (v==MAXULONG) return 0;
        if ((v&mask)==expected) return 1;
        KeStallExecutionProcessor(1);
    }
    return 0;
}
static int update(volatile ULONG *p,ULONG bits)
{
    ULONG v=rr(p);
    if (v==MAXULONG || (v&bits)) return 0;
    ww(p,v|bits);
    return wait_bit(p,bits,bits);
}
// Linux qcom_scm-smc.c:41-58,130-152. x6 is the Qualcomm resume cookie.
// Keep the ABI narrow, including at the transport boundary. Never replay
// after an ambiguous completion, WAITQ or unsupported calling convention.
__declspec(noinline) int K60Smc13(uint32_t fn,uint32_t info,const uint64_t *a,
                                 int32_t *transport,int64_t *result)
{
    if (!a || !transport || !result) return 1;
    int query=fn==0x42000601 || fn==0x42000207;
    if (fn!=0x42000601 && a[0]!=13) return 1;
    switch (fn) {
    case 0x42000601:
        if (a[0]!=0x02000201 && a[0]!=0x02000202 && a[0]!=0x02000205 &&
            a[0]!=0x02000206 && a[0]!=0x02000207) return 1;
        // fall through
    case 0x42000207:
        if (info!=1 || a[1] || a[2]) return 1;
        break;
    case 0x42000201:
        if (info!=130 || !a[1] || (a[1]&4095) || a[1]>=(1ULL<<36) || a[2]) return 1;
        break;
    case 0x42000202:
        if (info!=3 || a[1]!=BOARD_ZAP_PA || a[2]!=4096) return 1;
        break;
    case 0x42000205: case 0x42000206:
        if (info!=1 || a[1] || a[2]) return 1;
        break;
    default: return 1;
    }
    *transport=-1; *result=-1;
    uint64_t command=fn,cookie=0;
    unsigned busy=0;
    for (unsigned i=0;i<64;i++) {
        register uint64_t x0 __asm__("x0")=command,x1 __asm__("x1")=info;
        register uint64_t x2 __asm__("x2")=a[0],x3 __asm__("x3")=a[1],x4 __asm__("x4")=a[2];
        register uint64_t x5 __asm__("x5")=0,x6 __asm__("x6")=cookie,x7 __asm__("x7")=0;
        __asm__ volatile("dsb sy\n\tsmc #0\n\tisb"
            : "+r"(x0),"+r"(x1),"+r"(x2),"+r"(x3),"+r"(x4),"+r"(x5),"+r"(x6),"+r"(x7)
            : : "x8","x9","x10","x11","x12","x13","x14","x15","x16","x17","cc","memory");
        if (x0==1) { command=1; cookie=x6; continue; }
        if ((int32_t)x0==-12 && command==fn && busy++<20) {
            LARGE_INTEGER delay;
            delay.QuadPart=-300000;
            if (KeDelayExecutionThread(KernelMode,FALSE,&delay)!=STATUS_SUCCESS) return 2;
            continue;
        }
        // Positive monitor statuses (including WAITQ) are not a completed
        // call. Never issue PAS shutdown over an unresolved continuation.
        if ((int64_t)x0>0) return 2;
        *transport=(int32_t)x0; *result=(int64_t)x1;
        return x0!=0 || x1!=(uint64_t)query;
    }
    return 2;
}
// Test the Windows execution context after EBS. Only a live K9GP
// handoff permits probing. Availability grants no ownership by itself.
static int windows_pas13(void)
{
    static const uint32_t ids[]={0x02000201,0x02000202,0x02000205,0x02000206,0x02000207,13};
    if (KeGetCurrentIrql()!=PASSIVE_LEVEL) return 0;
    for (unsigned i=0;i<6;i++) {
        const uint64_t args[]={ids[i],0,0};
        int32_t transport;
        int64_t result;
        if (K60Smc13(i==5?0x42000207:0x42000601,1,args,&transport,&result)) return 0;
    }
    return 1;
}

// Like KGSL, serialize the whole operation including SCM continuations.
// No spinning across a sleeping SMC. Reject concurrent submissions.
static volatile LONG pas_taken;

// This key can only deny a repeated native claim. It grants no permissions.
// Deliberately leave it until the SYSTEM hive is unloaded, even on error.
static struct k60_native *pas_owner;
__declspec(noinline) int K60Reserve(struct k60_native *n)
{
    UNICODE_STRING key=RTL_CONSTANT_STRING(
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\K60Pas13Consumed");
    OBJECT_ATTRIBUTES attr;
    ULONG disposition=0;
    HANDLE h=NULL;
    InitializeObjectAttributes(&attr,&key,OBJ_CASE_INSENSITIVE|OBJ_KERNEL_HANDLE,NULL,NULL);
    if (KeGetCurrentIrql()!=PASSIVE_LEVEL ||
        InterlockedCompareExchange(&pas_taken,1,0)!=0) return 0;
    NTSTATUS st=ZwCreateKey(&h,KEY_QUERY_VALUE,&attr,0,NULL,REG_OPTION_VOLATILE,&disposition);
    if (!NT_SUCCESS(st) || !h) return 0;
    if (ZwClose(h)!=STATUS_SUCCESS || disposition!=REG_CREATED_NEW_KEY) return 0;
    pas_owner=n;
    fence_io();
    return 1;
}

static int native_scm(void *opaque,uint32_t token,uint32_t fn,uint32_t info,
                      const uint64_t *a,int32_t *rc,int64_t *result)
{
    struct k60_native *n=opaque;
    if (n!=pas_owner || !token || token!=n->epoch || n->held!=7 || n->online!=7 || !a ||
        KeGetCurrentIrql()!=PASSIVE_LEVEL || InterlockedCompareExchange(&n->busy,1,0)) return 1;
    int shutdown=fn==0x42000206;
    int ok=shutdown ? (n->stage==N_STOP && n->pas && n->pas!=~0u) :
        (n->stage==N_OWNED && !n->fault &&
         ((!n->pas && fn==0x42000201 && n->published && n->published==a[1]) ||
          (n->pas==1 && fn==0x42000202) ||
          (n->pas==2 && fn==0x42000205 && n->published==BOARD_ZAP_PA)));
    if (ok) {
        n->pas=~0u; // uncertain completion requires shutdown
        int completion=K60Smc13(fn,info,a,rc,result);
        ok=!completion;
        if (completion==1) n->pas=0xfe; // completed refusal, shutdown required
        if (ok) n->pas=shutdown?0:fn&255;
        else InterlockedExchange(&n->fault,1);
    }
    InterlockedExchange(&n->busy,0);
    return !ok;
}
// KGSL gen7_complete_rpmh_votes and gen7_gmu_pwrctrl_suspend.
// GMU word numbers start at GPU base; GPUCC byte offsets start at 0x3d90000.
#define GM(n,r) ((n)->gmu+((r)-0x1a000))
#define CC(n,r) ((n)->gmu+((0x28000+(r))/4))
static int quiesce(struct k60_native *n)
{
    ww(GM(n,0x1f8f1),1);
    for (unsigned i=0;i<10;i++)
        if (!wait_bit(n->rscc+0x346+i*0xa8,1,1)) return 0;
    ww(GM(n,0x23b14),7);
    ww(GM(n,0x23b10),0);
    return rr(GM(n,0x23b10))==0;
}
static int held_reset(struct k60_native *n)
{
    return rr(GM(n,0x1f800))==1 && wait_bit(CC(n,0x9058),1,1) &&
        wait_bit(CC(n,0x9358),1,1) && wait_bit(CC(n,0x958c),1,1);
}
__declspec(noinline) int K60HoldReset(struct k60_native *n)
{
    if (rr(GM(n,0x1f800))!=1 || !wait_bit(n->core+0x3c46,2,2)) return 0;
    if (!update(CC(n,0x9058),1) || !update(CC(n,0x9358),1) ||
        !update(CC(n,0x958c),1)) return 0;
    KeStallExecutionProcessor(1);
    return held_reset(n);
}
// QSMMUv500 TBU debug halt and outstanding bitmap. Refuse a stale snapshot,
// active tracer or foreign halt. Never issue a synthetic ATOS transaction.
static int empty_snapshot(volatile ULONG *t)
{
    volatile ULONG64 *ctrl=(volatile ULONG64 *)(t+0x130/4);
    volatile ULONG64 *stat=(volatile ULONG64 *)(t+0x178/4);
    ULONG64 orig=READ_REGISTER_ULONG64(ctrl);
    if ((orig&0x480c0) || (READ_REGISTER_ULONG64(stat)&1)) return 0;
    WRITE_REGISTER_ULONG64(ctrl,orig|0x80);
    fence_io();
    WRITE_REGISTER_ULONG64(ctrl,orig|0x40000);
    fence_io();
    int empty=0;
    for (unsigned j=0;j<1000;j++) {
        ULONG64 v=READ_REGISTER_ULONG64(stat);
        if (v==~0ULL) break;
        if (v&1) {
            empty=READ_REGISTER_ULONG64((volatile ULONG64 *)(t+0x138/4))==0;
            break;
        }
        KeStallExecutionProcessor(1);
    }
    WRITE_REGISTER_ULONG64(ctrl,orig);
    fence_io();
    return empty && READ_REGISTER_ULONG64(ctrl)==orig &&
        !(READ_REGISTER_ULONG64(stat)&1);
}
// Both TBU halt controls and both ACKs must stay asserted through
// stream revocation, bank invalidation and the final fresh captures.
static int isolated(struct k60_native *n)
{
    if (!held_reset(n) || rr(n->core+0x3c45)!=2 ||
        (rr(n->core+0x3c46)&3)!=2) return 0;
    for (unsigned i=0;i<2;i++) {
        ULONG req=rr(n->tbu[i]),ack=rr(n->tbu[i]+8);
        if (req==MAXULONG || !(req&(1u<<16)) || ack==MAXULONG || !(ack&2)) return 0;
    }
    return 1;
}

static int confirm_empty(struct k60_native *n)
{
    for (unsigned i=0;i<2;i++)
        if (!isolated(n) || !empty_snapshot(n->tbu[i])) return 0;
    fence_io();
    return isolated(n);
}

__declspec(noinline) int K60DrainGpu(struct k60_native *n)
{
    if (!held_reset(n) || !wait_bit(n->core+0x3c46,2,2)) return 0;
    for (unsigned i=0;i<2;i++) {
        volatile ULONG *t=n->tbu[i];
        if (!t || (rr(t+8)&2) || !update(t,1u<<16) || !wait_bit(t+8,2,2)) return 0;
    }
    return confirm_empty(n);
}
// Refuse foreign streams, bypass routes and unexpected global modes.
__declspec(noinline) int K60Revoke(struct k60_native *n)
{
    volatile ULONG *m=n->mmu;
    static const ULONG sid[]={5,0x405,0,0x400,1,0x401};
    if (rr(m)!=0x002b0406 || rr(m+8)!=0x4c017e18 || !held_reset(n)) return 0;
    for (unsigned i=0;i<24;i++) {
        ULONG id=rr(m+0x200+i),route=rr(m+0x300+i);
        if (id==MAXULONG || route==MAXULONG) return 0;
        if (i>=6) {
            if ((id>>31) && !(route&0x30000) && (route&255)<2) return 0;
        } else if (route!=0x20000 && (route!=(ULONG)(i<2) || id!=(0x80000000|sid[i])))
            return 0;
    }
    for (unsigned i=0;i<6;i++) {
        ww(m+0x300+i,0x20000);
        if (rr(m+0x300+i)!=0x20000) return 0;
    }
    return 1;
}
__declspec(noinline) int K60SyncBanks(struct k60_native *n)
{
    volatile ULONG *m=n->mmu;
    ULONG id1=rr(m+9),pages=1u<<(((id1>>28)&7)+1);
    if ((id1>>31) || pages>32 || (id1&255)<2 || (id1&255)>pages || !held_reset(n)) return 0;
    for (unsigned i=0;i<6;i++) if (rr(m+0x300+i)!=0x20000) return 0;
    for (unsigned i=0;i<2;i++) {
        volatile ULONG *cb=m+(pages+i)*1024;
        if ((rr(cb)&1) && (rr(cb+9)>>16)!=(2-i)) return 0;
        ww(cb,0);
        if (rr(cb)) return 0;
        ww(cb+0x618/4,0);
        ww(cb+0x7f0/4,MAXULONG);
        if (!wait_bit(cb+0x7f4/4,1,0)) return 0;
    }
    fence_io();
    for (unsigned i=0;i<6;i++) if (rr(m+0x300+i)!=0x20000) return 0;
    for (unsigned i=0;i<2;i++) {
        volatile ULONG *cb=m+(pages+i)*1024;
        if (rr(cb) || (rr(cb+0x7f4/4)&1)) return 0;
    }
    return confirm_empty(n);
}

// Only on firmware which maintains CX access and exclusive GPU ownership
// through D0 exit. Do not access RBBM while the GX rail is off.
static int mask_source(struct k60_native *n,unsigned i)
{
    if (i==0) {
        // RBBM may be inaccessible with GX in reset. The line was masked
        // while accessible and is still exclusively connected to KMDF.
        if (n->stage>=N_RESET) return held_reset(n);
        ULONG state=rr(GM(n,0x1f8d0));
        if (state==MAXULONG) return 0;
        if (state&1) return 1; // cold reset, sources disabled
        if ((state&2) || rr(GM(n,0x1f8ec))) return 0;
        ww(n->core+0x38,0);
        return !rr(n->core+0x38);
    }
    volatile ULONG *reg=i==1?GM(n,0x1f993):GM(n,0x23b06);
    ww(reg,MAXULONG);
    return rr(reg)==(i==1?MAXULONG:0xff00003f);
}
struct k60_irq { struct k60_native *native; unsigned line; };
typedef struct k60_irq K60_IRQ;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(K60_IRQ,GetK60Line)
static BOOLEAN native_isr(WDFINTERRUPT irq,ULONG message)
{
    (void)message;
    struct k60_irq *l=GetK60Line(irq);
    InterlockedExchange(&l->native->fault,1);
    return (BOOLEAN)mask_source(l->native,l->line);
}
static NTSTATUS irq_enable(WDFINTERRUPT irq,WDFDEVICE dev)
{
    (void)dev;
    struct k60_irq *l=GetK60Line(irq);
    if (!mask_source(l->native,l->line)) return STATUS_DEVICE_HARDWARE_ERROR;
    InterlockedOr(&l->native->online,1L<<l->line);
    return STATUS_SUCCESS;
}
static NTSTATUS irq_disable(WDFINTERRUPT irq,WDFDEVICE dev)
{
    (void)dev;
    struct k60_irq *l=GetK60Line(irq);
    InterlockedAnd(&l->native->online,~(1L<<l->line));
    // Polling clients never unmask sources. No MMIO on surprise removal.
    return STATUS_SUCCESS;
}
static BOOLEAN sync_irq(WDFINTERRUPT irq,WDFCONTEXT context)
{
    struct k60_irq *l=GetK60Line(irq);
    return l->native==context && (l->native->online&(1<<l->line)) &&
        mask_source(l->native,l->line);
}
static int line_op(struct k60_native *n,uint32_t op,uint64_t gsi,uint64_t vector)
{
    unsigned i=0;
    while (i<3 && lines[i]!=gsi) ++i;
    if (i==3 || !vector || n->vectors[i]!=vector || !n->irq[i]) return 1;
    unsigned bit=1u<<i;
    if (op==RELEASE_IRQ) {
        if (!(n->held&bit) || (n->stage!=N_PARK && n->stage!=N_OWNED)) return 1;
        n->held&=~bit;
        return 0;
    }
    if ((op==MASK_IRQ && (n->held&bit)) || (op==CHECK_IRQ && !(n->held&bit)) ||
        !WdfInterruptSynchronize(n->irq[i],sync_irq,n)) return 1;
    n->held|=bit;
    return 0;
}
static int native_op(void *opaque,uint32_t gen,uint32_t op,uint64_t key,uint64_t value,uint32_t *out)
{
    struct k60_native *n=opaque;
    if (!out || !gen) return 1;
    if (op==CLAIM) {
        if (pas_owner!=n || key!=13 || value!=BOARD_ZAP_PA || n->epoch || n->stage || n->fault ||
            n->online!=7 || !n->ticket || n->ticket==gen ||
            rr(GM(n,0x1f800))!=1 || rr(GM(n,0x1f8d0))==MAXULONG ||
            !(rr(GM(n,0x1f8d0))&1) || rr(n->core+0x3c45) ||
            (rr(n->core+0x3c46)&3) || !windows_pas13() ||
            n->online!=7 || n->fault) return 1;
        n->epoch=*out=n->ticket;
        n->stage=N_OWNED;
        return 0;
    }
    if (gen!=n->epoch) return 1;
    switch (op) {
    case MASK_IRQ: case CHECK_IRQ: case RELEASE_IRQ:
        return line_op(n,op,key,value);
    case LIVE: return n->fault || n->online!=7 || n->held!=7 || n->stage!=N_OWNED;
    case PUBLISH:
        if (n->stage!=N_OWNED || n->fault || n->held!=7 || n->online!=7) return 1;
        if (n->pas==0 && !n->published && key && !(key&4095) && value==4096 &&
            key<(1ULL<<36) && (key<BOARD_ZAP_PA || key>=BOARD_ZAP_PA+BOARD_ZAP_LEN))
            n->published=key;
        else if (n->pas==2 && n->published && key==BOARD_ZAP_PA && value && value<=4096)
            n->published=key;
        else return 1;
        fence_io();
        return 0;
    case DROP:
        if (n->held || (n->stage!=N_PARK && n->stage!=N_OWNED)) return 1;
        n->stage=N_END;
        n->epoch=0;
        return 0;
    default: break;
    }
    if (n->held!=7 || n->online!=7 || n->busy) return 1;
    switch (op) {
    case QUIESCE:
        if (n->stage!=N_OWNED || n->pas==~0u || !quiesce(n)) return 1;
        n->stage=N_STOP; *out=1; return 0;
    case PERMIT_READ: case PERMIT_WRITE: return n->stage!=N_STOP;
    case WAIT_ACK:
        if (n->stage!=N_STOP || key!=100) return 1;
        for (unsigned i=0;i<5;i++) KeStallExecutionProcessor(20);
        return 0;
    case HARD_RESET:
        if (n->stage!=N_STOP || n->pas || !K60HoldReset(n)) return 1;
        n->stage=N_RESET; return 0;
    case DRAIN:
        if (n->stage!=N_RESET || !K60DrainGpu(n)) return 1;
        n->stage=N_DRAIN; *out=n->epoch; return 0;
    case REVOKE_ROUTES:
        if (key!=63 || n->stage!=N_DRAIN || !K60Revoke(n)) return 1;
        n->stage=N_BLOCK; return 0;
    case SYNC_TLB:
        if (key!=3 || n->stage!=N_BLOCK || !K60SyncBanks(n)) return 1;
        n->stage=N_SYNC; return 0;
    case RESTORE_VOTES:
        // A dedicated, pinned floor == ceiling is mandatory. No lowering
        // a rail which may still serve another SoC client. One cold run only.
        if (n->stage!=N_SYNC || !isolated(n)) return 1;
        n->stage=N_PARK; return 0;
    default:return 1;
    }
}
