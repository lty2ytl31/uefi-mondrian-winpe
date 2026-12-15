// SPDX-License-Identifier: GPL-2.0-only
// SM8475 (Redmi K60 mondrian) KMDF LowerFilter board service provider for diagnostics or a trusted platform.
// Gates all MMIO mappings and leases on a valid ACPI OEM7 handoff from UEFI.
#include "owner.h"
#include "../kmd/first/power_table.h"
#include <wdf.h>
#include "status.h"

#define BOARD_RSC_PA  0x17a20000ULL
#define BOARD_RSC_LEN 0x10000u
#define BOARD_GCC_PA  0x00100000ULL
#define BOARD_GCC_LEN 0x1f4200u
#define BOARD_ZAP_PA  0x8b91a000ULL
#define BOARD_ZAP_LEN 0x2000u
#define BOARD_CDB_PA  0x80860000ULL
#define BOARD_CDB_LEN 0x20000u

#include "platform.h"
#include "native.h"

typedef struct {
    struct k60_cycle cycle;
    struct k60_native native;
    BOOLEAN trusted,full;
    volatile ULONG *rsc;
    volatile ULONG *gcc;
    volatile ULONG *zap;
    struct k60_limit limits[K60_RAILS];
    LONG refs;
    LONG acquired;
    LONG seq;
    LONG ready;
    LONG stopped;
} K60_BOARD_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(K60_BOARD_CTX, BoardCtx)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD BoardAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE BoardPrepare;
EVT_WDF_DEVICE_RELEASE_HARDWARE BoardRelease;

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)rd16(p) | ((uint32_t)rd16(p + 2) << 16);
}

static BOOLEAN ParseOem7Limits(struct k60_limit limits[K60_RAILS])
{
    ULONG ids[256], bytes = 0, count = 0;
    if (!NT_SUCCESS(ExEnumerateSystemFirmwareTables(0x41435049, ids, sizeof(ids), &bytes)) ||
        bytes > sizeof(ids) || (bytes & 3)) return FALSE;
    for (ULONG i = 0; i < bytes / 4; i++) if (ids[i] == 0x374d454f) count++;
    if (count != 1) return FALSE;

    uint8_t *buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, A730_OEM_BYTES, 0x4230364bu);
    if (!buf) return FALSE;
    BOOLEAN ok = FALSE;
    bytes = 0;
    if (NT_SUCCESS(ExGetSystemFirmwareTable(0x41435049, 0x374d454f, buf, A730_OEM_BYTES, &bytes)) &&
        bytes == A730_OEM_BYTES) {
        uint8_t sum = 0;
        for (ULONG i = 0; i < A730_OEM_BYTES; i++) sum = (uint8_t)(sum + buf[i]);
        if (sum == 0 && rd32(buf) == 0x374d454f && rd32(buf + 36) == K60_MODEL && rd32(buf + 44) == 1) {
            const uint8_t *p = buf + 48;
            static const char want[2][8] = { "mx.lvl", "cx.lvl" };
            ok = TRUE;
            for (unsigned r = 0; r < 2; r++) {
                const uint8_t *rec = p + 144 + (r + 1) * 24;
                for (unsigned j = 0; j < 8; j++) {
                    if (rec[j] != (uint8_t)want[r][j]) { ok = FALSE; break; }
                }
                if (!ok) break;
                uint32_t addr = rd32(rec + 16);
                uint32_t len = rd16(rec + 20);
                uint32_t off = rd16(rec + 22);
                const uint32_t aux = 144 + 24 * 7;
                if (!addr || (addr & 3) || (len & 1) || len <= 2 || len > 512 ||
                    48 + aux + off + len > A730_OEM_BYTES) {
                    ok = FALSE;
                    break;
                }
                const uint8_t *data = p + aux + off;
                while (len > 2 && !rd16(data + len - 2)) len -= 2;
                uint32_t max_idx = (len / 2) - 1;
                if (max_idx == 0) { ok = FALSE; break; }
                if (max_idx > 15) max_idx = 15;
                limits[r].address = addr;
                limits[r].floor = 0;
                limits[r].ceiling = max_idx;
            }
        }
    }
    ExFreePoolWithTag(buf, 0x4230364bu);
    return ok;
}

static void BoardRef(PVOID ctx)
{
    K60_BOARD_CTX *b = ctx;
    if (b) InterlockedIncrement(&b->refs);
}

static void BoardDeref(PVOID ctx)
{
    K60_BOARD_CTX *b = ctx;
    if (b) InterlockedDecrement(&b->refs);
}

static int BoardLive(PVOID ctx)
{
    K60_BOARD_CTX *b = ctx;
    return b && InterlockedCompareExchange(&b->ready, 1, 1) == 1 &&
           InterlockedCompareExchange(&b->acquired, 1, 1) == 1 &&
           b->rsc && b->gcc && b->zap && (!b->full || valid_cycle(&b->cycle));
}

static int pas_ready(void *cookie)
{
    return BoardLive(cookie) ? 0 : 1;
}

static int pas_publish(void *cookie, const PongZapMemory *mem, size_t len)
{
    K60_BOARD_CTX *b=cookie;
    if (!BoardLive(b) || !b->full || !mem || !mem->cpu ||
        (b->cycle.phase==3 && mem->cpu!=(volatile uint8_t *)b->zap) ||
        (uint64_t)MmGetPhysicalAddress((PVOID)mem->cpu).QuadPart!=mem->physical) return 1;
    return K60Publish(&b->cycle,mem,len);
}

static int pas_scm(void *cookie, uint32_t fn, uint32_t arginfo, const uint64_t args[3],
                   int32_t *transport, int64_t *secure_result)
{
    K60_BOARD_CTX *b=cookie;
    if (!BoardLive(b) || !b->full) return 1;
    return K60Secure(&b->cycle,fn,arginfo,args,transport,secure_result);
}

static NTSTATUS acquire(PVOID ctx, struct k60_grant *g, ULONG len, BOOLEAN full)
{
    K60_BOARD_CTX *b = ctx;
    if (!b || !g || len != sizeof(*g)) return STATUS_INVALID_PARAMETER;
    if (InterlockedCompareExchange(&b->ready, 1, 1) != 1 || !b->rsc || !b->gcc || !b->zap)
        return STATUS_DEVICE_NOT_READY;
    if (InterlockedCompareExchange(&b->acquired, 1, 0) != 0)
        return STATUS_DEVICE_BUSY;
    InterlockedExchange(&b->stopped, 0);
    RtlZeroMemory(g, sizeof(*g));
    g->model = K60_MODEL;
    g->sequence = (uint32_t)InterlockedIncrement(&b->seq);
    if (!g->sequence) g->sequence = (uint32_t)InterlockedIncrement(&b->seq);
    if (full && (!b->trusted || !K60Claim(&b->cycle,g->sequence))) {
        InterlockedExchange(&b->ready,0);
        InterlockedExchange(&b->acquired,0);
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    b->full=full;
    if (full && b->native.ticket) g->sequence=b->native.epoch;
    for (uint32_t i = 0; i < 6; i++) g->slots[i] = i;
    g->gmu_bank = 1;
    RtlCopyMemory(g->limits, b->limits, sizeof(g->limits));
    g->rsc = (struct k60_region){ b->rsc, BOARD_RSC_PA, BOARD_RSC_LEN };
    g->gcc = (struct k60_region){ b->gcc, BOARD_GCC_PA, BOARD_GCC_LEN };
    g->pas = (PongZapOps){ b, 64, pas_ready, pas_publish, pas_scm };
    g->reserved = (PongZapMemory){ (volatile uint8_t *)b->zap, BOARD_ZAP_PA, BOARD_ZAP_LEN };
    g->command_db = (struct a730_span){ BOARD_CDB_PA, BOARD_CDB_LEN };
    return STATUS_SUCCESS;
}

static NTSTATUS BoardAcquire(PVOID ctx,struct k60_grant *g,ULONG len)
{ return acquire(ctx,g,len,FALSE); }
static NTSTATUS BoardAcquireFull(PVOID ctx,struct k60_grant *g,ULONG len)
{ return acquire(ctx,g,len,TRUE); }

static NTSTATUS BoardRecover(PVOID ctx)
{
    K60_BOARD_CTX *b = ctx;
    if (!b) return STATUS_INVALID_PARAMETER;
    if (b->full) {
        if (!b->acquired || !K60Recover(&b->cycle)) return STATUS_DEVICE_HARDWARE_ERROR;
    } else if (!BoardLive(b)) return STATUS_DEVICE_NOT_READY;
    InterlockedExchange(&b->ready, 0);
    InterlockedExchange(&b->stopped, 1);
    return STATUS_SUCCESS;
}

static int BoardStopped(PVOID ctx)
{
    K60_BOARD_CTX *b = ctx;
    return b && InterlockedCompareExchange(&b->stopped, 0, 0) != 0;
}

static void BoardReleaseLease(PVOID ctx)
{
    K60_BOARD_CTX *b = ctx;
    if (!b) return;
    if (b->full) {
        InterlockedExchange(&b->ready,0);
        if (!b->cycle.closing && !K60Recover(&b->cycle)) return;
        if (!K60Drop(&b->cycle)) return;
    }
    InterlockedExchange(&b->acquired, 0);
}

static void UnmapAll(K60_BOARD_CTX *b)
{
    struct k60_native *n=&b->native;
    if (n->mmu) { MmUnmapIoSpace((PVOID)n->mmu,0x40000); n->mmu=NULL; }
    if (n->rscc) { MmUnmapIoSpace((PVOID)n->rscc,0x10000); n->rscc=NULL; }
    for (unsigned i=0;i<2;i++) if (n->tbu[i]) {
        MmUnmapIoSpace((PVOID)n->tbu[i],4096);
        n->tbu[i]=NULL;
    }
    if (b->cycle.core) {
        MmUnmapIoSpace((PVOID)b->cycle.core,0x40000);
        b->cycle.core=NULL;
    }
    if (b->cycle.gmu) {
        MmUnmapIoSpace((PVOID)b->cycle.gmu,0x37000);
        b->cycle.gmu=NULL;
    }
    if (b->zap) { MmUnmapIoSpace((PVOID)b->zap, BOARD_ZAP_LEN); b->zap = NULL; }
    if (b->gcc) { MmUnmapIoSpace((PVOID)b->gcc, BOARD_GCC_LEN); b->gcc = NULL; }
    if (b->rsc) { MmUnmapIoSpace((PVOID)b->rsc, BOARD_RSC_LEN); b->rsc = NULL; }
}

// Only the two translated windows used by recovery. The main driver
// separately checks all seven ranges before requesting a grant.
static BOOLEAN MapRecovery(struct k60_cycle *c,WDFCMRESLIST raw,WDFCMRESLIST list)
{
    if (!raw || !list) return FALSE;
    ULONG total=WdfCmResourceListGetCount(raw);
    if ((total!=10 && total!=12) || WdfCmResourceListGetCount(list)!=total) return FALSE;
    unsigned found=0;
    for (ULONG i=0;i<total;i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR a=WdfCmResourceListGetDescriptor(raw,i);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r=WdfCmResourceListGetDescriptor(list,i);
        if (!a || !r || a->Type!=r->Type ||
            a->ShareDisposition!=CmResourceShareDeviceExclusive ||
            r->ShareDisposition!=CmResourceShareDeviceExclusive) return FALSE;
        if (r->Type==CmResourceTypeInterrupt) {
            if ((a->Flags|r->Flags)&(CM_RESOURCE_INTERRUPT_LATCHED|CM_RESOURCE_INTERRUPT_MESSAGE))
                return FALSE;
            unsigned j=0;
            while (j<3 && a->u.Interrupt.Vector!=lines[j]) j++;
            if (j==3 || (found&(1u<<j))) return FALSE;
            c->vectors[j]=r->u.Interrupt.Vector;
            found|=1u<<j;
        } else if (r->Type==CmResourceTypeMemory) {
            if ((a->Flags|r->Flags)&(CM_RESOURCE_MEMORY_READ_ONLY|CM_RESOURCE_MEMORY_WRITE_ONLY))
                return FALSE;
            PHYSICAL_ADDRESS pa=r->u.Memory.Start;
            if (pa.QuadPart!=0x03d00000 && pa.QuadPart!=0x03d68000) continue;
            BOOLEAN core=pa.QuadPart==0x03d00000;
            ULONG len=core?0x40000:0x37000;
            volatile ULONG **dest=core?&c->core:&c->gmu;
            if (*dest || r->u.Memory.Length!=len || a->u.Memory.Length!=len ||
                a->u.Memory.Start.QuadPart!=pa.QuadPart) return FALSE;
            *dest=MmMapIoSpaceEx(pa,len,PAGE_READWRITE|PAGE_NOCACHE);
            if (!*dest) return FALSE;
        } else return FALSE;
    }
    return found==7 && c->core && c->gmu;
}

#include "handoff.inc"

NTSTATUS BoardPrepare(WDFDEVICE dev, WDFCMRESLIST raw, WDFCMRESLIST translated)
{
    K60_BOARD_CTX *b = BoardCtx(dev);
    InterlockedExchange(&b->ready, 0);
    if (b->seq || !ParseOem7Limits(b->limits)) return STATUS_SUCCESS;
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)BOARD_RSC_PA;
    b->rsc = MmMapIoSpaceEx(pa, BOARD_RSC_LEN, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)BOARD_GCC_PA;
    b->gcc = MmMapIoSpaceEx(pa, BOARD_GCC_LEN, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)BOARD_ZAP_PA;
    b->zap = MmMapIoSpaceEx(pa, BOARD_ZAP_LEN, PAGE_READWRITE | PAGE_NOCACHE);
    if (!b->rsc || !b->gcc || !b->zap) {
        UnmapAll(b);
        return STATUS_SUCCESS;
    }
    struct k60_platform *bus=&b->cycle.bus;
    NTSTATUS query=WdfFdoQueryForInterface(dev,&K60_PLATFORM_V1,&bus->header,sizeof(*bus),1,NULL);
    if (query==STATUS_SUCCESS) {
        if (bus->header.Version!=1 || bus->header.Size!=sizeof(*bus) ||
            !bus->header.InterfaceReference || !bus->header.InterfaceDereference ||
            !bus->header.Context || !bus->op || !bus->scm) {
            if (bus->header.InterfaceDereference)
                bus->header.InterfaceDereference(bus->header.Context);
            UnmapAll(b);
            return STATUS_REVISION_MISMATCH;
        }
        if (!MapRecovery(&b->cycle,raw,translated)) {
            bus->header.InterfaceDereference(bus->header.Context);
            UnmapAll(b);
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
        b->trusted=TRUE;
    } else if (query==STATUS_NOT_SUPPORTED && translated &&
               WdfCmResourceListGetCount(translated)==12) {
        NTSTATUS st=PrepareLocal(b,dev,raw,translated);
        if (st!=STATUS_SUCCESS) { UnmapAll(b); return st; }
        b->trusted=TRUE;
    } else if (query!=STATUS_NOT_SUPPORTED) {
        UnmapAll(b);
        return NT_SUCCESS(query)?STATUS_UNSUCCESSFUL:query;
    }
    InterlockedExchange(&b->ready, 1);
    return STATUS_SUCCESS;
}

NTSTATUS BoardRelease(WDFDEVICE dev, WDFCMRESLIST list)
{
    UNREFERENCED_PARAMETER(list);
    K60_BOARD_CTX *b = BoardCtx(dev);
    InterlockedExchange(&b->ready, 0);
    if (b->cycle.epoch || b->acquired || b->refs) return STATUS_DEVICE_BUSY;
    if (b->trusted) {
        INTERFACE *h=&b->cycle.bus.header;
        if (!b->native.ticket) h->InterfaceDereference(h->Context);
        b->trusted=FALSE;
    }
    UnmapAll(b);
    return STATUS_SUCCESS;
}

static EVT_WDF_DEVICE_PROCESS_QUERY_INTERFACE_REQUEST FullQuery;
static NTSTATUS FullQuery(WDFDEVICE dev,LPGUID id,PINTERFACE out,PVOID data)
{
    (void)id; (void)data;
    K60_BOARD_CTX *b=BoardCtx(dev);
    if (!b->trusted) return STATUS_NOT_SUPPORTED;
    if (!b->ready || out->Size!=sizeof(struct k60_owner) || out->Version!=2)
        return STATUS_DEVICE_NOT_READY;
    return STATUS_SUCCESS;
}

NTSTATUS BoardAdd(WDFDRIVER drv, PWDFDEVICE_INIT init)
{
    UNREFERENCED_PARAMETER(drv);
    WdfFdoInitSetFilter(init);
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = BoardPrepare;
    pnp.EvtDeviceReleaseHardware = BoardRelease;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);

    WDF_OBJECT_ATTRIBUTES attr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, K60_BOARD_CTX);
    WDFDEVICE dev;
    NTSTATUS st = WdfDeviceCreate(&init, &attr, &dev);
    if (!NT_SUCCESS(st)) return st;

    K60_BOARD_CTX *b = BoardCtx(dev);
    struct k60_owner iface;
    RtlZeroMemory(&iface, sizeof(iface));
    iface.header.Size = sizeof(iface);
    iface.header.Version = 2;
    iface.header.Context = b;
    iface.header.InterfaceReference = BoardRef;
    iface.header.InterfaceDereference = BoardDeref;
    iface.acquire = BoardAcquire;
    iface.live = BoardLive;
    iface.recover = BoardRecover;
    iface.stopped = BoardStopped;
    iface.release = BoardReleaseLease;

    WDF_QUERY_INTERFACE_CONFIG cfg;
    WDF_QUERY_INTERFACE_CONFIG_INIT(&cfg, &iface.header, &K60_CX_PROBE, NULL);
    st=WdfDeviceAddQueryInterface(dev,&cfg);
    if (!NT_SUCCESS(st)) return st;
    iface.acquire=BoardAcquireFull;
    WDF_QUERY_INTERFACE_CONFIG_INIT(&cfg,&iface.header,&K60_BOARD_V2,FullQuery);
    return WdfDeviceAddQueryInterface(dev,&cfg);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, BoardAdd);
    return WdfDriverCreate(driver, registry, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
