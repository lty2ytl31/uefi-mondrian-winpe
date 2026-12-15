// SPDX-License-Identifier: GPL-2.0-only
// The panel gate serializes all transitions and the complete fence wait.
static BOOLEAN ready(PANEL *a,struct a730_windows *w)
{
    return w && w->device==a->post.handle && w->used && !w->released &&
        w->attempt.seq && w->attempt.phase==COMPLETE && !w->attempt.fault &&
        !w->retained && w->mmu.active && !w->mmu.job && w->auth.ready &&
        !w->auth.poisoned && w->board && w->board->stopped &&
        w->board->exclusive && w->board->exclusive(w->board->cookie);
}

NTSTATUS A730PanelAttach(HANDLE h,const A730_PANEL_QUEUE *q)
{
    PANEL *a=h;
    RUN(a);
    if (a->route!=Detached) return leave(a,STATUS_INVALID_DEVICE_STATE);
    if (!q || !q->recover || !q->upload || ((ULONG_PTR)q->upload&3) ||
        q->bytes<a->post.screen.bytes) return leave(a,STATUS_INVALID_PARAMETER);
    ULONG_PTR src=(ULONG_PTR)q->upload,dst=(ULONG_PTR)a->post.screen.pixels;
    if ((src>dst?src-dst:dst-src)<a->post.screen.bytes ||
        src>MAXULONG_PTR-a->post.screen.bytes) return leave(a,STATUS_INVALID_ADDRESS);
    if (!a->awake || !a->child || !ready(a,q->gpu))
        return leave(a,STATUS_DEVICE_NOT_READY);
    a->queue=*q;
    a->generation=q->gpu->attempt.seq;
    a->route=Attached;
    return leave(a,0);
}

static NTSTATUS isolate(PANEL *a)
{
    struct a730_windows *w=a->queue.gpu;
    a->route=Draining;
    if (w->retained || w->mmu.job) {
        if (!w->board->stopped(w->board->cookie) &&
            !a->queue.recover(w)) return STATUS_DEVICE_HARDWARE_ERROR;
        if (!w->board->stopped(w->board->cookie)) return STATUS_DEVICE_HARDWARE_ERROR;
    }
    // Retained jobs belong to the GPU owner until A730FirstRelease.
    KeMemoryBarrier();
    a->post.quarantined=FALSE;
    a->route=Isolated;
    return 0;
}

static NTSTATUS detach(PANEL *a)
{
    if (a->route==Draining) {
        NTSTATUS st=isolate(a);
        if (st) return st;
    }
    a->route=Detached;
    a->generation=0;
    RtlZeroMemory(&a->queue,sizeof(a->queue));
    return 0;
}

NTSTATUS A730PanelDetach(HANDLE h,struct a730_windows *w)
{
    PANEL *a=h;
    RUN(a);
    if (!w || w!=a->queue.gpu) return leave(a,STATUS_INVALID_PARAMETER);
    return leave(a,detach(a));
}

static NTSTATUS draw(PANEL *a,const DXGKARG_PRESENT_DISPLAYONLY *p)
{
    struct a730_windows *w=a->queue.gpu;
    if (a->route==Attached) {
        if (ready(a,w) && w->attempt.seq==a->generation) {
            NTSTATUS st=A730QueuePresent(w,&a->post,p,a->queue.upload,a->queue.bytes);
            if (!st || (st==STATUS_INVALID_PARAMETER && !a->post.quarantined)) return st;
        }
        a->route=Draining;
    }
    if (a->route==Draining) {
        NTSTATUS st=isolate(a);
        if (st) return st;
    }
    return A730DesktopPresent(&a->post.screen,p);
}
