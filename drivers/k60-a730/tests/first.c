// SPDX-License-Identifier: GPL-2.0-only
// Offline WDK callbacks. Never linked into either kernel library.
#include "../kmd/first/windows.h"
#include "../kmd/first/power_table.h"

struct fixture {
    unsigned mode, stopped, maps, unmaps, published, calls, gcc[4];
    struct a730_windows w;
    struct a730_board board;
    DXGKRNL_INTERFACE dx;
    union { CM_RESOURCE_LIST list; unsigned char buf[1024]; } resources;
    struct a730_sync sync;
    unsigned signal;
};
_Static_assert(sizeof(struct fixture) <= 65536, "fixture storage");

// Only this test peer supplies a synthetic initialized adapter. The platform
// driver does not advertise a display miniport or accept these packets.
__declspec(dllexport) void session(struct fixture *f)
{
    A730SyncInit(&f->sync,f);
}
__declspec(dllexport) NTSTATUS transfer(struct fixture *f,void *packet,unsigned len,unsigned mode)
{
    struct a730_state backend={0x07030002,2097152,0,0,6,1};
    DXGKARG_ESCAPE args={0};
    args.hDevice=f;
    args.pPrivateDriverData=packet;
    args.PrivateDriverDataSize=len;
    switch (mode) {
    case 1: backend.ready=0; break;
    case 2: backend.missing=UNIT_BIT(A730_SMMU); break;
    case 3: args.hDevice=&f->sync; break;
    case 4: backend.gmem_base=1; break;
    case 5: backend.chip=0xffff07030002ULL; break;
    }
    return A730SessionEscape(&f->sync,&backend,&args);
}
__declspec(dllexport) void signal_frame(struct fixture *f,unsigned handle)
{
    f->signal=handle;
}
__declspec(dllexport) uint64_t arm(struct fixture *f,unsigned h)
{
    return A730SyncArm(&f->sync,h);
}
__declspec(dllexport) int finish(struct fixture *f,unsigned h,uint64_t t,int ok)
{
    return A730SyncFinish(&f->sync,h,t,ok);
}

static NTSTATUS APIENTRY info(HANDLE h, PDXGK_DEVICE_INFO i)
{
    i->TranslatedResourceList = &((struct fixture *)h)->resources.list;
    return STATUS_SUCCESS;
}

static const unsigned maps[][2] = {
    {0x3d00000,0x40000}, {0x3d68000,0x37000}, {0x3d50000,0x10000},
    {0xb290000,0x10000}, {0x3da0000,0x40000}
};
static NTSTATUS APIENTRY map(HANDLE h, PHYSICAL_ADDRESS a, ULONG n, BOOLEAN io,
                            BOOLEAN user, MEMORY_CACHING_TYPE cache, PVOID *out)
{
    struct fixture *f = h;
    if (io || user || cache != MmNonCached || f->maps >= 5 ||
        a.QuadPart != maps[f->maps][0] || n != maps[f->maps][1] ||
        (f->mode == 4 && f->maps == 3)) return STATUS_INVALID_PARAMETER;
    *out = (void *)(uintptr_t)a.QuadPart;
    f->maps++;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY unmap(HANDLE h, PVOID ptr)
{
    struct fixture *f = h;
    if (f->unmaps >= f->maps ||
        (uintptr_t)ptr != maps[f->maps - f->unmaps - 1][0]) return STATUS_INVALID_PARAMETER;
    f->unmaps++;
    return STATUS_SUCCESS;
}
static int exclusive(void *h) { return ((struct fixture *)h)->mode != 2; }
static int stopped(void *h) { return ((struct fixture *)h)->stopped; }
static int ready(void *h) { return ((struct fixture *)h)->mode == 3; }
static int publish(void *h, const PongZapMemory *mem, size_t len)
{
    struct fixture *f = h;
    if (!len || len > mem->bytes) return 1;
    if (!f->published && mem->cpu != f->w.config.metadata.cpu) return 1;
    if (f->published && (mem->cpu != f->board.reserved.cpu ||
                         f->calls != 2 || len < 2236)) return 1;
    f->published++;
    return 0;
}
static int scm(void *h, uint32_t fn, uint32_t info, const uint64_t a[3],
               int32_t *transport, int64_t *status)
{
    struct fixture *f = h;
    const uint32_t width = f->board.pas.smccc_width == 64 ? 0x40000000 : 0;
    if (a[0] != 13 || f->w.attempt.wptr != 10 || f->w.attempt.rptr != 10) return 1;
    if (!f->calls && (fn != (width|0x2000201) || info != 130 || f->published != 1 ||
                      a[1] != f->w.config.metadata.physical || a[2])) return 1;
    if (f->calls == 1 && (fn != (width|0x2000202) || info != 3 ||
                          a[1] != 0x8b91a000ULL || a[2] != 4096)) return 1;
    if (f->calls == 2 && (fn != (width|0x2000205) || info != 1 ||
                          f->published != 2 || a[1] || a[2])) return 1;
    if (f->calls >= 3) return 1;
    f->calls++;
    *transport = f->mode == 7 ? -1 : 0;
    *status = f->mode == 6 && f->calls == 3 ? -1 : 0;
    return 0;
}
static uint32_t *gcc(void *h, uint32_t off)
{
    const unsigned reg[] = {0x62000,0x81004,0x81010,0x81018};
    for (unsigned i = 0; i < 4; i++)
        if (off == reg[i]) return &((struct fixture *)h)->gcc[i];
    return NULL;
}
static int get(void *h, uint32_t off, uint32_t *v)
{
    uint32_t *p = gcc(h,off);
    if (!p) return 0;
    *v = *p;
    return 1;
}
static int put(void *h, uint32_t off, uint32_t v)
{
    uint32_t *p = gcc(h,off);
    if (!p) return 0;
    *p = v;
    return 1;
}

__declspec(dllexport) int export_power(const uint8_t *db, uint8_t *out)
{
    return a730_export_power(db,A730_DB_BYTES,out,A730_OEM_BYTES);
}
struct crs {
    uint32_t ranges, irqs;
    struct a730_span spans[7];
};
__declspec(dllexport) NTSTATUS start(struct fixture *f, unsigned mode,
    const struct a730_blob *blobs, const struct crs *resources, uint8_t *zap, unsigned seq)
{
    f->mode = mode;
    f->gcc[1] = 1;
    f->board = (struct a730_board){
        f,exclusive,stopped,get,put,{0,1,2,3,4,5},1,
        {f,(mode == 8 || mode == 9) ? 32 : 64,ready,publish,scm},{zap,0x8b91a000ULL,8192},{0x80860000,0x20000}
    };
    if (mode == 5) f->board.slots[5] = 0;
    f->dx.DeviceHandle = f;
    f->dx.DxgkCbGetDeviceInformation = info;
    f->dx.DxgkCbMapMemory = map;
    f->dx.DxgkCbUnmapMemory = unmap;
    f->resources.list.Count = 1;
    CM_PARTIAL_RESOURCE_LIST *p = &f->resources.list.List[0].PartialResourceList;
    if (resources->ranges > 7 || resources->irqs > 3) return STATUS_INVALID_PARAMETER;
    for (unsigned i = 0; i < resources->ranges; ++i) {
        CM_PARTIAL_RESOURCE_DESCRIPTOR *r = &p->PartialDescriptors[p->Count++];
        r->Type = CmResourceTypeMemory;
        r->u.Memory.Start.QuadPart = resources->spans[i].start;
        r->u.Memory.Length = (ULONG)resources->spans[i].size;
    }
    for (unsigned i = 0; i < resources->irqs; ++i) {
        CM_PARTIAL_RESOURCE_DESCRIPTOR *r = &p->PartialDescriptors[p->Count++];
        r->Type = CmResourceTypeInterrupt;
        r->u.Interrupt.Vector = 80+i;
    }
    if (f->signal)
        return A730FirstSynced(&f->sync,f->signal,&f->w,&f->dx,&f->board,blobs,seq);
    return A730FirstStart(&f->w,&f->dx,&f->board,blobs,seq);
}

__declspec(dllexport) NTSTATUS repeat(struct fixture *f, const struct a730_blob *blobs)
{
    return A730FirstStart(&f->w,&f->dx,&f->board,blobs,2);
}
__declspec(dllexport) NTSTATUS release(struct fixture *f, unsigned reset)
{
    f->stopped = reset;
    return A730FirstRelease(&f->w);
}
__declspec(dllexport) void report(const struct fixture *f, unsigned *dst)
{
    const struct a730_attempt *a = &f->w.attempt;
    const unsigned values[] = {
        a->phase,a->fault,a->retain,a->writes,a->reg,a->observed,a->clock_phase,
        a->accepted,a->wptr,a->rptr,a->scratch,a->fence,f->w.missing,
        f->w.mmu.last,f->w.mmu.active,f->w.auth.ready,f->w.auth.poisoned,
        f->w.zap.phase,f->maps,f->unmaps,f->published,f->calls,f->w.released
    };
    RtlCopyMemory(dst,values,sizeof(values));
}

static NTSTATUS APIENTRY post_info(HANDLE h,PDXGK_DISPLAY_INFORMATION v)
{
    struct fixture *f=h;
    *v=(DXGK_DISPLAY_INFORMATION){1440,3200,5760,D3DDDIFMT_A8R8G8B8};
    v->PhysicAddress.QuadPart=f->mode==42?0xbab00000:0xb8000000;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY post_map(HANDLE h,PHYSICAL_ADDRESS pa,ULONG bytes,
    BOOLEAN io,BOOLEAN user,MEMORY_CACHING_TYPE cache,PVOID *out)
{
    if (!h || io || user || cache!=MmWriteCombined || bytes!=18432000 ||
        pa.QuadPart!=0xb8000000) return STATUS_INVALID_PARAMETER;
    *out=(PVOID)(uintptr_t)pa.QuadPart;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY post_unmap(HANDLE h,PVOID p)
{
    return h && (uintptr_t)p==0xb8000000?STATUS_SUCCESS:STATUS_INVALID_PARAMETER;
}
__declspec(dllexport) NTSTATUS screen(struct fixture *f,UINT32 *pixels,
    UINT32 *upload,UINT32 *src,UINT32 bad)
{
    A730_POST a={0};
    A730_DISPLAY display={&f->w,&a,upload,18432000,0,0};
    DXGKRNL_INTERFACE dx={0};
    dx.DeviceHandle=f;
    dx.DxgkCbAcquirePostDisplayOwnership=post_info;
    dx.DxgkCbMapMemory=post_map;
    dx.DxgkCbUnmapMemory=post_unmap;
    if (bad==1) f->mode=42;
    if (bad==2) f->mode=2;
    NTSTATUS st=A730DisplayStart(&display,&dx);
    f->mode=0;
    if (st) return st;
    if (pixels!=a.screen.pixels) return STATUS_DATA_ERROR;
    if (bad==3) display.generation++;
    if (bad==4) f->mode=2;
    RECT rects[]={{0,0,1440,33},{3,3199,8,3200}};
    DXGKARG_PRESENT_DISPLAYONLY p={0};
    p.pSource=src;
    p.BytesPerPixel=4;
    p.Pitch=5760;
    p.NumDirtyRects=2;
    p.pDirtyRect=rects;
    st=A730PresentDisplayOnly(&display,&p);
    f->mode=0;
    DXGK_DISPLAY_INFORMATION old;
    NTSTATUS end=A730DisplayStop(&display,&old);
    if (a.quarantined && !end) return STATUS_SUCCESS;
    return st?st:end;
}

__declspec(dllexport) void near_end(struct fixture *f)
{
    f->w.attempt.wptr=f->w.attempt.rptr=8183;
}

// Simulated Dxgkrnl only. Sentinels in unused slots are never called.
static unsigned registered;
NTSTATUS DxgkInitializeDisplayOnlyDriver(PDRIVER_OBJECT driver,PUNICODE_STRING path,
                                         PKMDDOD_INITIALIZATION_DATA t)
{
    if (!driver || !path || t->DxgkDdiPresentDisplayOnly!=A730PresentDisplayOnly)
        return STATUS_INVALID_PARAMETER;
    registered++;
    return registered==1?STATUS_UNSUCCESSFUL:STATUS_SUCCESS;
}
__declspec(dllexport) int registration(void)
{
    UNICODE_STRING path={0};
    KMDDOD_INITIALIZATION_DATA t;
    PDRIVER_OBJECT owner=(PDRIVER_OBJECT)&t;
    RtlFillMemory(&t,sizeof(t),1);
    t.Version=DXGKDDI_INTERFACE_VERSION;
    t.DxgkDdiPresentDisplayOnly=NULL;
    PDXGKDDI_COMMITVIDPN saved=t.DxgkDdiCommitVidPn;
    t.DxgkDdiCommitVidPn=NULL;
    if (A730RegisterDisplay(owner,&path,&t)!=STATUS_INVALID_PARAMETER || registered) return 1;
    t.DxgkDdiCommitVidPn=saved;
    if (A730RegisterDisplay(owner,&path,&t)!=STATUS_UNSUCCESSFUL ||
        t.DxgkDdiPresentDisplayOnly || registered!=1) return 2;
    if (A730RegisterDisplay(owner,&path,&t) || registered!=2 ||
        t.DxgkDdiPresentDisplayOnly!=A730PresentDisplayOnly) return 3;
    if (A730RegisterDisplay(owner,&path,&t)!=STATUS_INVALID_PARAMETER || registered!=2) return 4;
    return 0;
}
