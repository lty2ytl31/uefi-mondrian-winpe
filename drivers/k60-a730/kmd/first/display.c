// SPDX-License-Identifier: GPL-2.0-only
#include "windows.h"

static BOOLEAN live(struct a730_windows *w)
{
    return w && w->used && !w->released && !w->retained && w->mmu.active &&
           w->attempt.phase==COMPLETE && !w->attempt.fault && w->attempt.seq &&
           w->auth.ready && !w->auth.poisoned && w->board && w->board->exclusive &&
           w->board->exclusive(w->board->cookie);
}

// Start only after board authorization and first-frame validation.
NTSTATUS A730DisplayStart(A730_DISPLAY *a,const DXGKRNL_INTERFACE *dx)
{
    if (!a || !a->post || !a->upload || !dx) return STATUS_INVALID_PARAMETER;
    if (InterlockedCompareExchange(&a->busy,1,0)) return STATUS_DEVICE_BUSY;
    NTSTATUS st=STATUS_DEVICE_NOT_READY;
    if (!a->generation && live(a->gpu) && a->gpu->device==dx->DeviceHandle) {
        UINT32 gen=a->gpu->attempt.seq;
        st=A730PostAcquire(a->post,dx);
        if (st==STATUS_SUCCESS) {
            if (a->bytes<a->post->screen.bytes || !live(a->gpu) ||
                gen!=a->gpu->attempt.seq) {
                DXGK_DISPLAY_INFORMATION old;
                st=A730PostRelease(a->post,&old);
                if (st==STATUS_SUCCESS) st=STATUS_DEVICE_NOT_READY;
            } else a->generation=gen;
        }
    }
    InterlockedExchange(&a->busy,0);
    return st;
}

NTSTATUS A730DisplayStop(A730_DISPLAY *a,DXGK_DISPLAY_INFORMATION *out)
{
    if (!a || !a->gpu || !a->post || !out) return STATUS_INVALID_PARAMETER;
    if (InterlockedCompareExchange(&a->busy,1,0)) return STATUS_DEVICE_BUSY;
    NTSTATUS st=STATUS_DEVICE_BUSY;
    if (!a->gpu->retained && !a->gpu->mmu.job) {
        st=A730PostRelease(a->post,out);
        if (st==STATUS_SUCCESS) a->generation=0;
    }
    InterlockedExchange(&a->busy,0);
    return st;
}

// WDK 28000 DXGKDDI_PRESENTDISPLAYONLY is synchronous at PASSIVE_LEVEL.
// The adapter owner provides nonpaged staging and holds PnP rundown.
NTSTATUS APIENTRY A730PresentDisplayOnly(CONST HANDLE handle,
                                         IN_CONST_PDXGKARG_PRESENT_DISPLAYONLY p)
{
    A730_DISPLAY *a=handle;
    if (!a || !p || !a->gpu || !a->post || !a->upload)
        return STATUS_INVALID_PARAMETER;
    if (InterlockedCompareExchange(&a->busy,1,0)) return STATUS_DEVICE_BUSY;
    struct a730_windows *w=a->gpu;
    NTSTATUS st=STATUS_DEVICE_NOT_READY;
    if (live(w) && a->generation==w->attempt.seq &&
        a->post->handle==w->device)
        st=A730QueuePresent(w,a->post,p,a->upload,a->bytes);
    InterlockedExchange(&a->busy,0);
    return st;
}
