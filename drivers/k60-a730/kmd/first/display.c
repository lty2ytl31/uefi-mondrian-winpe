// SPDX-License-Identifier: GPL-2.0-only
#include "windows.h"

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
    if (w->board && w->board->exclusive && w->board->exclusive(w->board->cookie) &&
        w->used && !w->released && w->mmu.active && w->auth.ready && !w->auth.poisoned)
        st=A730QueuePresent(w,a->post,p,a->upload,a->bytes);
    InterlockedExchange(&a->busy,0);
    return st;
}
