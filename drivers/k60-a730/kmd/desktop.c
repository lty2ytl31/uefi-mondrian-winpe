// SPDX-License-Identifier: GPL-2.0-only
#include "wddm.h"

static BOOLEAN valid(const RECT *r, LONG w, LONG h)
{
    return r->left >= 0 && r->top >= 0 && r->left < r->right &&
           r->top < r->bottom && r->right <= w && r->bottom <= h;
}

// Synchronous reference path. Use the new image even for moved rectangles:
// overlapping source and destination never feed back into the next move.
NTSTATUS A730DesktopPresent(const A730_SCANOUT *s,
                            const DXGKARG_PRESENT_DISPLAYONLY *p)
{
    if (!s || !p || !s->pixels || !p->pSource || p->VidPnSourceId ||
        p->BytesPerPixel != 4 || p->Flags.Value > 1 ||
        !s->width || !s->height || s->width > 8192 || s->height > 8192 ||
        s->stride < 4*s->width || s->bytes < (SIZE_T)s->stride*s->height ||
        (((ULONG_PTR)s->pixels | (ULONG_PTR)p->pSource | s->stride | p->Pitch) & 3) ||
        p->NumMoves > 4096 || p->NumDirtyRects > 4096 ||
        (p->NumMoves && !p->pMoves) || (p->NumDirtyRects && !p->pDirtyRect))
        return STATUS_INVALID_PARAMETER;
    UINT32 rot = p->Flags.Rotate ? s->rotation : D3DKMDT_VPPR_IDENTITY;
    if (rot < D3DKMDT_VPPR_IDENTITY || rot > D3DKMDT_VPPR_ROTATE270)
        return STATUS_NOT_SUPPORTED;
    BOOLEAN swap = rot == D3DKMDT_VPPR_ROTATE90 || rot == D3DKMDT_VPPR_ROTATE270;
    LONG w = swap ? s->height : s->width, h = swap ? s->width : s->height;
    if (p->Pitch < w*4) return STATUS_INVALID_PARAMETER;
    ULONG total = p->NumMoves + p->NumDirtyRects;
    for (ULONG i=0; i<total; ++i) {
        const RECT *r = i<p->NumMoves ? &p->pMoves[i].DestRect :
                                        &p->pDirtyRect[i-p->NumMoves];
        if (!valid(r,w,h)) return STATUS_INVALID_PARAMETER;
    }
    SIZE_T step = s->stride/4;
    for (ULONG i=0; i<total; ++i) {
        RECT r = i<p->NumMoves ? p->pMoves[i].DestRect : p->pDirtyRect[i-p->NumMoves];
        if (!valid(&r,w,h)) return STATUS_INVALID_PARAMETER;
        for (LONG y=r.top; y<r.bottom; ++y) {
            const UINT32 *row = (const UINT32 *)((const UINT8 *)p->pSource + (SIZE_T)y*p->Pitch);
            for (LONG x=r.left; x<r.right; ++x) {
                SIZE_T pos;
                switch (rot) {
                case D3DKMDT_VPPR_ROTATE270: pos = x*step + h-1-y; break;
                case D3DKMDT_VPPR_ROTATE180: pos = (h-1-y)*step + w-1-x; break;
                case D3DKMDT_VPPR_ROTATE90: pos = (w-1-x)*step + y; break;
                default: pos = y*step + x;
                }
                s->pixels[pos] = row[x];
            }
        }
    }
    KeMemoryBarrier();
    return STATUS_SUCCESS;
}
