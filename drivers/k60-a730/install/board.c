// SPDX-License-Identifier: GPL-2.0-only
// WDK 1.15 wdffdo.h:448-491. Mondrian DT 3e34760:719-725,5312-5321.
// No Windows board provider was found in the SM8475 reference ports.
#include "owner.h"
#include <wdf.h>
#include "board.h"
#include "../render/pattern.h"

#define TAG 0x30333741u
struct k60_session {
    struct k60_owner owner;
    struct k60_grant grant;
    struct a730_board board;
    struct k60_supply supply;
    struct a730_windows w;
    BOOLEAN referenced, acquired, reset_requested, reset_ok;
};

static int live(void *cookie)
{
    struct k60_session *s=cookie;
    return s->acquired && !s->reset_requested && s->owner.live(s->owner.header.Context);
}
int K60BoardCurrent(struct k60_session *s)
{
    if (!s || !live(s)) return 0;
    const struct a730_attempt *a=&s->w.attempt;
    return a->phase==COMPLETE && !a->fault && a->frame.generation==s->grant.sequence &&
           k60_valid_frame(&a->frame);
}
NTSTATUS K60ReadFrame(struct k60_session *s,struct k60_frame *out)
{
    // The sequential power-managed queue sees only a sealed CPU snapshot.
    // No DMA page, user input, device command, or MMIO is involved here.
    if (!out || !K60BoardCurrent(s)) return STATUS_DEVICE_NOT_READY;
    RtlCopyMemory(out,&s->w.attempt.frame,sizeof(*out));
    if (!live(s) || !k60_valid_frame(out)) {
        RtlZeroMemory(out,sizeof(*out));
        return STATUS_DEVICE_NOT_READY;
    }
    return STATUS_SUCCESS;
}
NTSTATUS K60Render(struct k60_session *s,const struct k60_ib *q,struct k60_pixels *out)
{
    if (!K60BoardCurrent(s)) return STATUS_DEVICE_NOT_READY;
    return A730SubmitIB(&s->w,q,out);
}
static int stopped(void *cookie)
{
    struct k60_session *s=cookie;
    return s->reset_ok && s->owner.stopped(s->owner.header.Context);
}

static int window(const struct k60_region *r, uint64_t start, uint64_t length)
{
    return r->physical==start && r->bytes==length && r->cpu &&
           !((uintptr_t)r->cpu & 4095) && (uintptr_t)r->cpu <= UINTPTR_MAX-length;
}
static volatile ULONG *word(struct k60_session *s,enum k60_bus bus,uint32_t at,int write)
{
    if ((at&3) || !live(s)) return NULL;
    if (bus==K60_GCC) {
        // Read the shared PLL. Never reprogram it.
        if ((!write && (at==0 || at==0x10 || at==0x14)) ||
            at==0x62000 || at==0x81004 || at==0x81010 || at==0x81018)
            return s->grant.gcc.cpu+at/4;
    } else if (bus==K60_RSC) {
        // DRV2 info, TCS IRQ, active TCS3 and read-only conflict checks
        // on TCS4. No write to IRQ enable, TCS4, sleep or wake sets.
        if ((!write && (at==0 || at==12 || at==0xd00 || at==0xd04 ||
                        (at>=0x1780 && at<0x1a20))) ||
            (write && at==0xd08) || (at>=0x14e0 && at<0x1780))
            return s->grant.rsc.cpu+at/4;
    }
    return NULL;
}
static int read_parent(void *cookie,enum k60_bus bus,uint32_t at,uint32_t *v)
{
    volatile ULONG *addr=word(cookie,bus,at,0);
    if (!addr) return 0;
    *v=READ_REGISTER_ULONG(addr);
    return 1;
}
static int write_parent(void *cookie,enum k60_bus bus,uint32_t at,uint32_t value)
{
    volatile ULONG *addr=word(cookie,bus,at,1);
    if (!addr || (bus==K60_RSC && at==0xd08 && value!=8)) return 0;
    WRITE_REGISTER_ULONG(addr,value);
    return 1;
}
static int gcc_read(void *cookie,uint32_t at,uint32_t *v)
{
    return read_parent(cookie,K60_GCC,at,v);
}
static int gcc_write(void *cookie,uint32_t at,uint32_t v)
{
    return write_parent(cookie,K60_GCC,at,v);
}

NTSTATUS K60StopBoard(struct k60_session **slot)
{
    struct k60_session *s=*slot;
    if (!s) return STATUS_SUCCESS;
    struct a730_windows *w=&s->w;
    struct k60_owner *o=&s->owner;
    if (w->power.writes || w->attempt.retain) {
        if (!s->reset_requested) {
            s->reset_requested=TRUE;
            s->reset_ok=o->recover(o->header.Context)==STATUS_SUCCESS;
        }
        // Never allow surprise removal or a failed reset to free pages
        // still visible to either master. A later release may recheck drain.
        if (!stopped(s)) return STATUS_DEVICE_HARDWARE_ERROR;
    }
    if (w->used && !w->released) {
        NTSTATUS st=A730FirstRelease(w);
        if (!NT_SUCCESS(st)) return st;
    }
    if (s->acquired) o->release(o->header.Context);
    if (s->referenced) o->header.InterfaceDereference(o->header.Context);
    ExFreePoolWithTag(s,TAG);
    *slot=NULL;
    return STATUS_SUCCESS;
}
static NTSTATUS connect(WDFDEVICE dev,struct k60_session *s,struct k60_status *out)
{
    struct k60_owner *o=&s->owner;
    struct k60_grant *g=&s->grant;
    NTSTATUS st=WdfFdoQueryForInterface(dev,&K60_BOARD_V2,&o->header,sizeof(*o),2,NULL);
    if (st==STATUS_NOT_SUPPORTED) {
        RtlZeroMemory(o,sizeof(*o));
        s->supply.probe_only=1;
        st=WdfFdoQueryForInterface(dev,&K60_CX_PROBE,&o->header,sizeof(*o),2,NULL);
    }
    if (st!=STATUS_SUCCESS) return st;
    if (!o->header.InterfaceDereference) return STATUS_INVALID_DEVICE_STATE;
    s->referenced=TRUE;
    if (o->header.Size!=sizeof(*o) || o->header.Version!=2 ||
        !o->header.InterfaceReference || !o->acquire || !o->live ||
        !o->recover || !o->stopped || !o->release) return STATUS_REVISION_MISMATCH;
    out->state=K60_REFUSED;
    st=o->acquire(o->header.Context,g,sizeof(*g));
    if (st!=STATUS_SUCCESS) return st;
    s->acquired=TRUE;
    if (g->model!=K60_MODEL || !live(s) ||
        !window(&g->rsc,0x17a20000,0x10000) ||
        !window(&g->gcc,0x100000,0x1f4200))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    s->board=(struct a730_board){s,live,stopped,gcc_read,gcc_write,{0},
                                  g->gmu_bank,g->pas,g->reserved,g->command_db};
    RtlCopyMemory(s->board.slots,g->slots,sizeof(g->slots));
    RtlCopyMemory(s->supply.limits,g->limits,sizeof(g->limits));
    s->supply.read=read_parent;
    s->supply.write=write_parent;
    return STATUS_SUCCESS;
}

NTSTATUS K60StartBoard(WDFDEVICE dev,struct k60_session **slot,struct k60_status *out,
                       struct k60_diag *diag,const struct a730_blob *images,const uint8_t *oem7)
{
    if (*slot) return STATUS_INVALID_DEVICE_STATE;
    out->state=K60_NO_OWNER;
    struct k60_session *s=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*s),TAG);
    if (!s) {
        out->state=K60_FAILED;
        out->start_status=STATUS_INSUFFICIENT_RESOURCES;
        return STATUS_SUCCESS;
    }
    *slot=s;
    NTSTATUS st=connect(dev,s,out);
    if (st==STATUS_SUCCESS) {
        out->state=K60_FAILED;
        struct a730_windows *w=&s->w;
        s->supply.oem7=oem7;
        st=A730ColdStart(w,&s->board,&s->supply,images,s->grant.sequence);
        out->rail_step=w->power.step;
        out->rail_fault=w->power.fault;
        out->rail_writes=w->power.writes;
        out->phase=w->attempt.phase;
        out->fault=w->attempt.fault;
        out->accepted=w->attempt.accepted;
        out->engine_writes=w->attempt.writes;
        if (diag) {
            diag->abi=K60_ABI;
            diag->clock_phase=w->attempt.clock_phase;
            diag->window=w->attempt.window;
            diag->reg=w->attempt.reg;
            diag->observed=w->attempt.observed;
            diag->retain=w->attempt.retain;
            diag->rail_step=w->power.step;
            diag->rail_fault=w->power.fault;
            if (w->mmu.poisoned) {
                diag->window=4;
                diag->reg=0x10000000u | w->mmu.fault_reg;
                diag->observed=w->mmu.fault_value;
            }
            if (diag->window==4 && w->mmu.stage>=3) {
                diag->scr0=w->mmu.stream.scr0;
                diag->id0=w->mmu.stream.id0;
                diag->global_fault=w->mmu.poisoned && w->mmu.fault_reg==0x48 ?
                    w->mmu.fault_value : w->mmu.stream.global_fault;
                diag->verified=w->mmu.stream.streams_verified;
            }
        }
        if (st==STATUS_SUCCESS && w->power.step==RAIL_READY &&
            w->attempt.phase==COMPLETE && w->attempt.accepted==5 &&
            w->attempt.fence==s->grant.sequence && w->attempt.scratch==w->attempt.tag &&
            K60BoardCurrent(s)) {
            out->state=K60_INITIALIZED;
            out->passed_fence=1;
            return STATUS_SUCCESS;
        }
        if (st==STATUS_SUCCESS) st=STATUS_DEVICE_HARDWARE_ERROR;
    }
    out->start_status=(uint32_t)st;
    st=K60StopBoard(slot);
    if (!NT_SUCCESS(st)) out->state=K60_QUARANTINE;
    // The status endpoint can remain online only after safe cleanup.
    return st;
}
