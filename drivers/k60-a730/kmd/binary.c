// SPDX-License-Identifier: GPL-2.0-only
// Binary synchronization for the first K60 WDDM worker. See Mesa drm.h
// 763-774,894-946,988-992 and vk_drm_syncobj.c:217-249,319-364. These
// are private device-local objects, without FD imports or timeline support.
#include "binary.h"

enum point_state { UNUSED, EMPTY, SUBMITTED, SIGNALED, LOST };
enum { IO_ERROR=-5, BAD_HANDLE=-9, IN_FLIGHT=-16, INVALID=-22, FULL=-28 };
_Static_assert(K60_SYNC_MAX==64,"six slot bits");

void A730SyncInit(struct a730_sync *s,HANDLE device)
{
    RtlZeroMemory(s,sizeof(*s));
    ExInitializePushLock(&s->lock);
    s->device=device;
}
static void enter(struct a730_sync *s)
{
    KeEnterCriticalRegion();
    ExAcquirePushLockExclusive(&s->lock);
}
static void leave(struct a730_sync *s)
{
    ExReleasePushLockExclusive(&s->lock);
    KeLeaveCriticalRegion();
}
static struct a730_point *point(struct a730_sync *s,uint32_t handle)
{
    struct a730_point *p=&s->slots[handle&63];
    return p->state!=UNUSED && p->generation==(handle>>6) ? p : NULL;
}

// Escape workers may sleep at PASSIVE_LEVEL. One stack event per waiter
// prevents a second waiter from clearing a wake. Link and test under the
// same lock. KernelMode wait guarantees the stack stays resident.
struct a730_waiter {
    struct a730_waiter *next;
    KEVENT event;
};
static void notify(struct a730_sync *s)
{
    for (struct a730_waiter *p=s->waiters;p;p=p->next)
        KeSetEvent(&p->event,IO_NO_INCREMENT,FALSE);
}

// One private token per submission, never exposed as a handle. A late
// completion cannot satisfy a later wait, even across reset and reuse.
uint64_t A730SyncArm(struct a730_sync *s,uint32_t handle)
{
    if (!s || !s->device) return 0;
    uint64_t token=0;
    enter(s);
    struct a730_point *p=point(s,handle);
    if (p && p->state==EMPTY && s->serial!=UINT64_MAX) {
        token=p->flight=++s->serial;
        p->state=SUBMITTED;
        notify(s);
    }
    leave(s);
    return token;
}

int A730SyncFinish(struct a730_sync *s,uint32_t handle,uint64_t ticket,int success)
{
    if (!s || !s->device || !ticket) return 0;
    enter(s);
    struct a730_point *p=point(s,handle);
    int ok=p && p->state==SUBMITTED && p->flight==ticket;
    if (ok) {
        p->flight=0;
        p->state=success ? SIGNALED : LOST;
        notify(s);
    }
    leave(s);
    return ok;
}

static int operate(struct a730_sync *s,struct k60_sync_msg *m)
{
    unsigned n=m->count,flags=m->flags;
    if (m->abi!=K60_SYNC_V1 || n>K60_SYNC_MAX || m->result) return INVALID;
    for (unsigned i=n;i<K60_SYNC_MAX;i++)
        if (m->handle[i]) return INVALID;
    switch (m->op) {
    case K60_SYNC_INFO:
        if (n || flags) return INVALID;
        m->result=K60_SYNC_MAX;
        return 0;
    case K60_SYNC_CREATE:
        if (n || (flags&~K60_SYNC_INITIAL)) return INVALID;
        for (unsigned i=0;i<K60_SYNC_MAX;i++) {
            struct a730_point *p=&s->slots[i];
            if (p->state!=UNUSED || p->generation==(UINT32_MAX>>6)) continue;
            p->state=flags ? SIGNALED : EMPTY;
            m->result=(++p->generation<<6)|i;
            return 0;
        }
        return FULL;
    case K60_SYNC_DESTROY:
        if (n!=1 || flags) return INVALID;
        break;
    case K60_SYNC_SIGNAL:
    case K60_SYNC_RESET:
        if (!n || flags) return INVALID;
        break;
    case K60_SYNC_POLL:
        if (!n || (flags&~(K60_SYNC_ALL|K60_SYNC_SUBMIT|K60_SYNC_AVAILABLE)))
            return INVALID;
        break;
    default: return INVALID;
    }

    // Validate all handles under the same lock before mutating any slot.
    unsigned count=0,first=n;
    for (unsigned i=0;i<n;i++) {
        struct a730_point *p=point(s,m->handle[i]);
        if (!p) return BAD_HANDLE;
        if (m->op!=K60_SYNC_DESTROY && p->state==LOST) return IO_ERROR;
        if (m->op!=K60_SYNC_POLL && p->state==SUBMITTED) return IN_FLIGHT;
        if (p->state==SIGNALED || (p->state==SUBMITTED && (flags&K60_SYNC_AVAILABLE))) {
            if (first==n) first=i;
            count++;
        }
    }
    if (m->op==K60_SYNC_POLL) {
        if (!count || ((flags&K60_SYNC_ALL) && count!=n)) return -K60_SYNC_PENDING;
        m->result=first;
    } else {
        for (unsigned i=0;i<n;i++)
            s->slots[m->handle[i]&63].state=m->op==K60_SYNC_DESTROY ? UNUSED :
                                          m->op==K60_SYNC_RESET ? EMPTY : SIGNALED;
    }
    return 0;
}

static int wait_for_points(struct a730_sync *s,struct k60_wait_msg *w)
{
    if (w->op.op!=K60_SYNC_POLL || !w->usec || w->usec>50000) return INVALID;
    struct a730_waiter node;
    LARGE_INTEGER timeout;
    timeout.QuadPart=-(LONGLONG)w->usec*10;
    enter(s);
    int rc=operate(s,&w->op);
    if (rc==-K60_SYNC_PENDING && s->sleepers>=K60_SYNC_MAX) rc=FULL;
    if (rc==-K60_SYNC_PENDING) {
        KeInitializeEvent(&node.event,NotificationEvent,FALSE);
        node.next=s->waiters;
        s->waiters=&node;
        ++s->sleepers;
        leave(s);
        NTSTATUS st=KeWaitForSingleObject(&node.event,Executive,KernelMode,FALSE,&timeout);
        enter(s);
        struct a730_waiter **walk=&s->waiters;
        while (*walk!=&node) walk=&(*walk)->next;
        *walk=node.next;
        --s->sleepers;
        rc=(st==STATUS_SUCCESS || st==STATUS_TIMEOUT) ? operate(s,&w->op) : IO_ERROR;
    }
    leave(s);
    return rc;
}

struct wire {
    uint32_t magic,nr,size;
    int32_t ret;
};
struct capability { uint64_t id,value; };

NTSTATUS A730SessionEscape(struct a730_sync *s,const struct a730_state *backend,
                           const DXGKARG_ESCAPE *args)
{
    if (!s || !s->device || !args || args->hDevice!=s->device ||
        !args->pPrivateDriverData || args->PrivateDriverDataSize!=1040)
        return STATUS_INVALID_PARAMETER;
    uint8_t *packet=args->pPrivateDriverData;
    struct wire h;
    RtlCopyMemory(&h,packet,sizeof(h));
    if (h.magic!=0x55504754) return STATUS_INVALID_PARAMETER;
    if (h.nr!=K60_WAIT_NR && h.nr!=K60_SYNC_NR && h.nr!=0x0c) return A730Escape(backend,args);
    if (!a730_backend_ready(backend)) return STATUS_DEVICE_NOT_READY;
    if (h.nr==K60_WAIT_NR) {
        struct k60_wait_msg w;
        if (h.size!=sizeof(w)) return STATUS_INVALID_PARAMETER;
        RtlCopyMemory(&w,packet+sizeof(h),sizeof(w));
        h.ret=wait_for_points(s,&w);
        if (!h.ret) RtlCopyMemory(packet+sizeof(h),&w,sizeof(w));
    } else if (h.nr==0x0c) {
        struct capability c;
        if (h.size!=sizeof(c)) return STATUS_INVALID_PARAMETER;
        RtlCopyMemory(&c,packet+sizeof(h),sizeof(c));
        if (c.id!=0x13 && c.id!=0x14) return STATUS_NOT_SUPPORTED;
        c.value=c.id==0x13; // binary only, no native timeline
        RtlCopyMemory(packet+sizeof(h),&c,sizeof(c));
        h.ret=0;
    } else {
        struct k60_sync_msg m;
        if (h.size!=sizeof(m)) return STATUS_INVALID_PARAMETER;
        RtlCopyMemory(&m,packet+sizeof(h),sizeof(m));
        enter(s);
        h.ret=operate(s,&m);
        if (!h.ret && (m.op==K60_SYNC_SIGNAL || m.op==K60_SYNC_RESET ||
                       m.op==K60_SYNC_DESTROY)) notify(s);
        leave(s);
        if (!h.ret) RtlCopyMemory(packet+sizeof(h),&m,sizeof(m));
    }
    RtlCopyMemory(packet,&h,sizeof(h));
    return STATUS_SUCCESS;
}
