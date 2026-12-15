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

// PASSIVE_LEVEL. Bind only after the platform has associated the POST
// display with this adapter. Never derive the address from a PCD alone.
NTSTATUS A730PostAcquireChecked(A730_POST *a,const DXGKRNL_INTERFACE *dx,
                                 const CM_PARTIAL_RESOURCE_LIST *list)
{
    if (!a || a->quarantined || a->screen.pixels || !dx || !dx->DxgkCbAcquirePostDisplayOwnership ||
        !dx->DxgkCbMapMemory || !dx->DxgkCbUnmapMemory)
        return STATUS_INVALID_PARAMETER;
    DXGK_DISPLAY_INFORMATION v = {0};
    NTSTATUS st = dx->DxgkCbAcquirePostDisplayOwnership(dx->DeviceHandle,&v);
    if (st != STATUS_SUCCESS) return st;
    UINT64 pa = v.PhysicAddress.QuadPart;
    UINT64 size = (UINT64)v.Pitch*v.Height;
    if (v.Width!=1440 || v.Height!=3200 || v.Pitch<5760 || (v.Pitch&3) ||
        (v.ColorFormat!=D3DDDIFMT_A8R8G8B8 && v.ColorFormat!=D3DDDIFMT_X8R8G8B8) ||
        (pa&4095) || pa<0xb8000000ULL || pa>=0xbab00000ULL || size>0xbab00000ULL-pa)
        return STATUS_NOT_SUPPORTED;
    if (list) {
        ULONG matches=0, memory=0;
        for (ULONG i=0;i<list->Count;i++) {
            const CM_PARTIAL_RESOURCE_DESCRIPTOR *r=&list->PartialDescriptors[i];
            if (r->Type!=CmResourceTypeMemory) continue;
            ++memory;
            if (r->Flags & CM_RESOURCE_MEMORY_READ_ONLY)
                continue;
            UINT64 start=r->u.Memory.Start.QuadPart,len=r->u.Memory.Length;
            if (pa>=start && size<=len && pa-start<=len-size) ++matches;
        }
        if (memory && matches!=1) return STATUS_CONFLICTING_ADDRESSES;
    }
    PVOID map = NULL;
    st = dx->DxgkCbMapMemory(dx->DeviceHandle,v.PhysicAddress,(ULONG)size,
                             FALSE,FALSE,MmWriteCombined,&map);
    if (st != STATUS_SUCCESS) return st;
    if (!map) return STATUS_INSUFFICIENT_RESOURCES;
    a->info=v;
    a->handle=dx->DeviceHandle;
    a->unmap=dx->DxgkCbUnmapMemory;
    a->screen=(A730_SCANOUT){map,size,v.Width,v.Height,v.Pitch,D3DKMDT_VPPR_IDENTITY};
    return STATUS_SUCCESS;
}

// Legacy queue callers verify translated resources in the adapter owner.
NTSTATUS A730PostAcquire(A730_POST *a,const DXGKRNL_INTERFACE *dx)
{
    return A730PostAcquireChecked(a,dx,NULL);
}

// Quiesce present and detach all GPU mappings before release.
NTSTATUS A730PostRelease(A730_POST *a,DXGK_DISPLAY_INFORMATION *out)
{
    if (!a || a->quarantined || !out || !a->screen.pixels || !a->unmap) return STATUS_INVALID_PARAMETER;
    NTSTATUS st=a->unmap(a->handle,(PVOID)a->screen.pixels);
    if (st==STATUS_SUCCESS) {
        *out=a->info;
        a->screen.pixels=NULL;
        a->unmap=NULL;
    }
    return st;
}

static RECT physical(RECT r,UINT32 rot,LONG w,LONG h)
{
    switch (rot) {
    case D3DKMDT_VPPR_ROTATE90: return (RECT){r.top,h-r.right,r.bottom,h-r.left};
    case D3DKMDT_VPPR_ROTATE180: return (RECT){w-r.right,h-r.bottom,w-r.left,h-r.top};
    case D3DKMDT_VPPR_ROTATE270: return (RECT){w-r.bottom,r.left,w-r.top,r.right};
    default: return r;
    }
}

// Mesa adreno_pm4.xml CP_MEMCPY, tu_device.cc:2488. Only kernel BO IOVAs.
// Fixed-size batches keep stack usage independent of panel height.
NTSTATUS A730PostPresent(A730_POST *a,const DXGKARG_PRESENT_DISPLAYONLY *p,A730_COPY *c)
{
    if (!a || a->quarantined || !a->screen.pixels) return STATUS_DEVICE_NOT_READY;
    A730_SCANOUT s=a->screen;
    if (!c) return A730DesktopPresent(&s,p);
    UINT64 limit=1ULL<<32;
    if (c->poisoned || !c->submit || !c->upload || c->upload==s.pixels ||
        c->bytes<s.bytes || !c->src || !c->dst || ((c->src|c->dst)&4095) ||
        s.bytes>limit || c->src>limit-s.bytes || c->dst>limit-s.bytes ||
        (c->src<c->dst+s.bytes && c->dst<c->src+s.bytes))
        return STATUS_INVALID_PARAMETER;
    s.pixels=c->upload;
    NTSTATUS st=A730DesktopPresent(&s,p);
    if (st!=STATUS_SUCCESS) return st;
    UINT32 words[6*32], n=0;
    for (ULONG i=0;i<p->NumDirtyRects+p->NumMoves;i++) {
        RECT r=i<p->NumMoves?p->pMoves[i].DestRect:p->pDirtyRect[i-p->NumMoves];
        UINT32 rot=p->Flags.Rotate?s.rotation:D3DKMDT_VPPR_IDENTITY;
        BOOLEAN swap=rot==D3DKMDT_VPPR_ROTATE90 || rot==D3DKMDT_VPPR_ROTATE270;
        if (!valid(&r,swap?s.height:s.width,swap?s.width:s.height))
            return STATUS_INVALID_PARAMETER;
        r=physical(r,rot,s.width,s.height);
        for (LONG y=r.top;y<r.bottom;y++) {
            UINT32 offset=y*s.stride+4*r.left;
            words[n++]=0x70758005;
            words[n++]=r.right-r.left;
            words[n++]=(UINT32)c->src+offset;
            words[n++]=0;
            words[n++]=(UINT32)c->dst+offset;
            words[n++]=0;
            if (n==192 || y+1==r.bottom) {
                st=c->submit(c->cookie,words,n);
                if (st!=STATUS_SUCCESS) goto fault;
                n=0;
            }
        }
    }
    if (n) st=c->submit(c->cookie,words,n);
fault:
    if (st!=STATUS_SUCCESS) {
        a->quarantined=TRUE;
        c->poisoned=TRUE;
    }
    return st;
}
