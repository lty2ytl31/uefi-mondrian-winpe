// SPDX-License-Identifier: GPL-2.0-only
#include "windows.h"
#include "../../render/pattern.h"

// The caller owns the adapter, worker lifetime, clocks and reset barrier.
// Never turn a successful fence-only test into a successful frame.
NTSTATUS A730FirstSynced(struct a730_sync *sync,uint32_t handle,struct a730_windows *w,
    const DXGKRNL_INTERFACE *dx,const struct a730_board *board,
    const struct a730_blob images[IMAGE_COUNT],uint32_t seq)
{
    if (!w || !dx || !board || !images || !seq) return STATUS_INVALID_PARAMETER;
    uint64_t ticket=A730SyncArm(sync,handle);
    if (!ticket) return STATUS_INVALID_DEVICE_STATE;
    NTSTATUS st=A730FirstStart(w,dx,board,images,seq);
    const struct a730_attempt *a=&w->attempt;
    if (NT_SUCCESS(st) && (a->phase!=COMPLETE || a->fault!=PASS || a->seq!=seq ||
        a->fence!=seq || !a->wptr || a->wptr!=a->rptr || a->frame.generation!=seq ||
        !k60_valid_frame(&a->frame)))
        st=STATUS_DEVICE_HARDWARE_ERROR;
    if (!A730SyncFinish(sync,handle,ticket,NT_SUCCESS(st))) return STATUS_INVALID_DEVICE_STATE;
    return st;
}
