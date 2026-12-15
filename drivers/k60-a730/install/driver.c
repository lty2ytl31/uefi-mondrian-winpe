// SPDX-License-Identifier: GPL-2.0-only
// K60 platform initialization. No display takeover or user GPU commands.
#include <ntddk.h>
#include <wdf.h>
#include "board.h"
#include "../kmd/first/power_table.h"
#include "../kmd/first/read_power.inc"
#include "images.inc"

NTSTATUS A730Firmware(const struct a730_blob *,struct a730_fw *);

#define TAG 0x30333741u
struct staging {
    UCHAR arena[K60_BYTES];
    ULONG queue[A730_HFI_BYTES/4];
    struct a730_gmu gmu;
    struct a730_boot boot;
    UCHAR oem7[A730_OEM_BYTES];
};
typedef struct _K60_CONTEXT {
    struct k60_status status;
    struct k60_diag diag;
    struct staging *ram;
    struct k60_session *session;
    BOOLEAN exact, entered;
} K60_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(K60_CONTEXT, ContextFor)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD K60Add;
EVT_WDF_DEVICE_PREPARE_HARDWARE K60Prepare;
EVT_WDF_DEVICE_RELEASE_HARDWARE K60Release;
EVT_WDF_DEVICE_D0_ENTRY K60D0Entry;
EVT_WDF_DEVICE_D0_EXIT K60D0Exit;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL K60Request;

// Hardware IDs are MULTI_SZ. Don't accept a substring or compatible ID.
BOOLEAN K60Match(const WCHAR *ids, ULONG bytes)
{
    if (!ids || (bytes & 1) || bytes < 4) return FALSE;
    ULONG n = bytes / sizeof(WCHAR);
    if (ids[n-1] || ids[n-2]) return FALSE;
    for (ULONG a = 0; a < n && ids[a]; ) {
        ULONG b = a;
        while (b < n && ids[b]) ++b;
        if (b-a == RTL_NUMBER_OF(K60_HWID)-1) {
            ULONG i = 0;
            for (; i < b-a; i++) {
                WCHAR c = ids[a+i];
                if (c >= L'a' && c <= L'z') c -= L'a'-L'A';
                if (c != K60_HWID[i]) break;
            }
            if (i == b-a) return TRUE;
        }
        a = b + 1;
    }
    return FALSE;
}

// Charge staging to one PnP lifetime, keep the actual GMU image and queue
// alive until release. Do not infer ownership from coverage or OEM7 alone.
NTSTATUS K60Stage(K60_CONTEXT *c, const struct a730_span *mem, ULONG n, ULONG irqs)
{
    if (c->ram || c->session) return STATUS_INVALID_DEVICE_STATE;
    struct k60_status s = {0};
    s.abi = K60_ABI;
    s.model = K60_MODEL;
    s.memory_count = n;
    s.irq_count = irqs;
    s.missing = a730_missing(mem,n,irqs);
    if (s.missing & (UNIT_BIT(A730_CORE) | UNIT_BIT(A730_CX) |
                     UNIT_BIT(A730_DEBUG) | UNIT_BIT(A730_IRQ)))
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    struct a730_fw fw;
    NTSTATUS st = A730Firmware(images,&fw);
    if (!NT_SUCCESS(st)) return st;
    struct staging *ram = ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*ram),TAG);
    if (!ram) return STATUS_INSUFFICIENT_RESOURCES;
    struct a730_hfi hfi;
    if (!a730_stage(&fw,ram->arena,sizeof(ram->arena),&ram->gmu) ||
        ram->gmu.bytes != K60_BYTES ||
        !a730_hfi_init(&hfi,(uint32_t *)ram->queue,sizeof(ram->queue),0x60002000u)) {
        ExFreePoolWithTag(ram,TAG);
        return STATUS_INVALID_IMAGE_FORMAT;
    }
    s.gmu_version = fw.gmu_version;
    s.sqe_version = fw.sqe_version;
    s.staged_bytes = ram->gmu.bytes;
    struct snapshot *snap = ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*snap),TAG);
    if (!snap) {
        ExFreePoolWithTag(ram,TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    st = read_power(snap);
    if (NT_SUCCESS(st)) {
        if (a730_prepare_boot(&ram->boot,&hfi,K60_MODEL,snap->db,sizeof(snap->db))
            != A730_PREPARED) st = STATUS_DEVICE_CONFIGURATION_ERROR;
        else {
            RtlCopyMemory(ram->oem7,snap->data.table,sizeof(ram->oem7));
            s.prepared = 1;
        }
    }
    ExFreePoolWithTag(snap,TAG);
    // Missing or invalid OEM7 is a reportable blocker on legacy firmware.
    s.power_status = (uint32_t)st;
    c->ram = ram;
    c->status = s;
    return STATUS_SUCCESS;
}

NTSTATUS K60Prepare(WDFDEVICE dev, WDFCMRESLIST raw, WDFCMRESLIST list)
{
    if (!list) return STATUS_DEVICE_CONFIGURATION_ERROR;
    ULONG count = WdfCmResourceListGetCount(list), n = 0, irq = 0;
    if (count > 64) return STATUS_DEVICE_CONFIGURATION_ERROR;
    ULONG tbus=0;
    BOOLEAN exact = (count == 10 || count == 12) && raw && WdfCmResourceListGetCount(raw) == count;
    ULONG gsi = 0;
    struct a730_span mem[32];
    for (ULONG i = 0; i < count; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r = WdfCmResourceListGetDescriptor(list,i);
        if (!r) return STATUS_DEVICE_CONFIGURATION_ERROR;
        PCM_PARTIAL_RESOURCE_DESCRIPTOR a = exact ? WdfCmResourceListGetDescriptor(raw,i) : NULL;
        if (!a || r->Type != a->Type || a->ShareDisposition != CmResourceShareDeviceExclusive ||
            r->ShareDisposition != CmResourceShareDeviceExclusive) exact = FALSE;
        if (r->Type == CmResourceTypeMemory) {
            if (n == RTL_NUMBER_OF(mem) || r->u.Memory.Start.QuadPart < 0 ||
                (r->Flags & (CM_RESOURCE_MEMORY_READ_ONLY | CM_RESOURCE_MEMORY_WRITE_ONLY)))
                return STATUS_DEVICE_CONFIGURATION_ERROR;
            LONGLONG pa=r->u.Memory.Start.QuadPart;
            if (count==12 && (pa==0x3de9000 || pa==0x3ded000)) {
                if (r->u.Memory.Length!=4096) return STATUS_DEVICE_CONFIGURATION_ERROR;
                tbus|=pa==0x3de9000?1:2;
            } else mem[n++] = (struct a730_span){(uint64_t)pa,r->u.Memory.Length};
            if (exact && (a->u.Memory.Start.QuadPart != r->u.Memory.Start.QuadPart ||
                          a->u.Memory.Length != r->u.Memory.Length ||
                          (a->Flags & (CM_RESOURCE_MEMORY_READ_ONLY | CM_RESOURCE_MEMORY_WRITE_ONLY))))
                exact = FALSE;
        } else if (r->Type == CmResourceTypeInterrupt &&
                   !(r->Flags & (CM_RESOURCE_INTERRUPT_LATCHED | CM_RESOURCE_INTERRUPT_MESSAGE))) {
            irq++;
            // Raw ACPI GSIs only. Windows translates the actual vectors.
            if (exact && !(a->Flags & (CM_RESOURCE_INTERRUPT_LATCHED | CM_RESOURCE_INTERRUPT_MESSAGE))) {
                switch (a->u.Interrupt.Vector) {
                case 332: gsi |= 1; break;
                case 336: gsi |= 2; break;
                case 337: gsi |= 4; break;
                }
            }
        }
    }
    K60_CONTEXT *c = ContextFor(dev);
    NTSTATUS st = K60Stage(c,mem,n,irq);
    if (NT_SUCCESS(st)) c->exact = exact && (count==10 || tbus==3) && irq == 3 && gsi == 7 && A730ExactResources(mem,n);
    return st;
}

NTSTATUS K60D0Entry(WDFDEVICE dev,WDF_POWER_DEVICE_STATE previous)
{
    UNREFERENCED_PARAMETER(previous);
    K60_CONTEXT *c = ContextFor(dev);
    if (!c->ram || c->entered || c->session) return STATUS_INVALID_DEVICE_STATE;
    c->entered = TRUE;
    struct k60_status *s = &c->status;
    RtlZeroMemory(&s->state,sizeof(*s)-FIELD_OFFSET(struct k60_status,state));
    RtlZeroMemory(&c->diag,sizeof(c->diag));
    c->diag.abi = K60_ABI;
    if (!c->exact || s->missing) {
        s->state = K60_RESOURCES;
        s->start_status = STATUS_DEVICE_CONFIGURATION_ERROR;
    } else if (!s->prepared) {
        s->state = K60_TABLE;
        s->start_status = s->power_status;
    } else return K60StartBoard(dev,&c->session,s,&c->diag,images,c->ram->oem7);
    return STATUS_SUCCESS;
}

NTSTATUS K60D0Exit(WDFDEVICE dev,WDF_POWER_DEVICE_STATE target)
{
    UNREFERENCED_PARAMETER(target);
    K60_CONTEXT *c = ContextFor(dev);
    NTSTATUS st = K60StopBoard(&c->session);
    if (NT_SUCCESS(st)) c->entered = FALSE;
    else c->status.state = K60_QUARANTINE;
    return st;
}

NTSTATUS K60Release(WDFDEVICE dev, WDFCMRESLIST resources)
{
    UNREFERENCED_PARAMETER(resources);
    K60_CONTEXT *c = ContextFor(dev);
    NTSTATUS st = K60StopBoard(&c->session);
    if (!NT_SUCCESS(st)) {
        c->status.state = K60_QUARANTINE;
        return st;
    }
    if (c->ram) ExFreePoolWithTag(c->ram,TAG);
    RtlZeroMemory(c,sizeof(*c));
    return STATUS_SUCCESS;
}

VOID K60Request(WDFQUEUE queue, WDFREQUEST request, size_t out, size_t in, ULONG code)
{
    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR written = 0;
    if (code==K60_IB_IOCTL && in==sizeof(struct k60_ib) && out==sizeof(struct k60_pixels)) {
        K60_CONTEXT *c=ContextFor(WdfIoQueueGetDevice(queue));
        PVOID src,dst;
        st=c->entered && c->status.state==K60_INITIALIZED && c->session ?
            WdfRequestRetrieveInputBuffer(request,in,&src,NULL) : STATUS_DEVICE_NOT_READY;
        if (NT_SUCCESS(st)) st=WdfRequestRetrieveOutputBuffer(request,out,&dst,NULL);
        if (NT_SUCCESS(st)) {
            // METHOD_BUFFERED aliases the two buffers. Freeze the input first.
            struct k60_ib *q=ExAllocatePool2(POOL_FLAG_NON_PAGED,in,TAG);
            if (!q) st=STATUS_INSUFFICIENT_RESOURCES;
            else {
                RtlCopyMemory(q,src,in);
                st=K60Render(c->session,q,dst);
                if (st==STATUS_SUCCESS) written=16+4*q->width*q->height;
                ExFreePoolWithTag(q,TAG);
            }
        }
    }
    if (code == K60_FRAME_IOCTL && !in && out == sizeof(struct k60_frame)) {
        K60_CONTEXT *c = ContextFor(WdfIoQueueGetDevice(queue));
        PVOID buffer;
        st = c->ram && c->entered && c->status.state == K60_INITIALIZED &&
             c->status.passed_fence && c->session ?
             WdfRequestRetrieveOutputBuffer(request,out,&buffer,NULL) : STATUS_DEVICE_NOT_READY;
        if (NT_SUCCESS(st)) {
            st = K60ReadFrame(c->session,buffer);
            if (NT_SUCCESS(st)) written = sizeof(struct k60_frame);
        }
    }
    if (code == K60_DIAG_IOCTL && !in && (out==K60_DIAG_V1_BYTES || out==sizeof(struct k60_diag))) {
        K60_CONTEXT *c = ContextFor(WdfIoQueueGetDevice(queue));
        PVOID buffer;
        st = c->ram && c->entered ?
             WdfRequestRetrieveOutputBuffer(request,out,&buffer,NULL) : STATUS_DEVICE_NOT_READY;
        if (NT_SUCCESS(st)) {
            RtlCopyMemory(buffer,&c->diag,out);
            written = out;
        }
    }
    if (code == K60_STATUS_IOCTL && !in && out == sizeof(struct k60_status)) {
        K60_CONTEXT *c = ContextFor(WdfIoQueueGetDevice(queue));
        PVOID buffer;
        st = c->ram && c->entered && c->status.state != K60_QUARANTINE &&
             (c->status.state != K60_INITIALIZED || K60BoardCurrent(c->session)) ?
             WdfRequestRetrieveOutputBuffer(request,out,&buffer,NULL) : STATUS_DEVICE_NOT_READY;
        if (NT_SUCCESS(st)) {
            RtlCopyMemory(buffer,&c->status,sizeof(c->status));
            written = sizeof(c->status);
        }
    }
    WdfRequestCompleteWithInformation(request,st,written);
}

NTSTATUS K60Add(WDFDRIVER driver, PWDFDEVICE_INIT init)
{
    UNREFERENCED_PARAMETER(driver);
    WCHAR ids[512];
    ULONG bytes = 0;
    NTSTATUS st = WdfFdoInitQueryProperty(init,DevicePropertyHardwareID,
                                          sizeof(ids),ids,&bytes);
    if (!NT_SUCCESS(st)) return st;
    if (bytes > sizeof(ids) || !K60Match(ids,bytes)) return STATUS_NO_SUCH_DEVICE;
    WDF_PNPPOWER_EVENT_CALLBACKS events;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&events);
    events.EvtDevicePrepareHardware = K60Prepare;
    events.EvtDeviceReleaseHardware = K60Release;
    events.EvtDeviceD0Entry = K60D0Entry;
    events.EvtDeviceD0Exit = K60D0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init,&events);
    WdfDeviceInitSetDeviceType(init,FILE_DEVICE_UNKNOWN);
    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs,K60_CONTEXT);
    attrs.ExecutionLevel = WdfExecutionLevelPassive;
    WDFDEVICE dev;
    st = WdfDeviceCreate(&init,&attrs,&dev);
    if (!NT_SUCCESS(st)) return st;
    st = WdfDeviceCreateDeviceInterface(dev,&K60_INTERFACE,NULL);
    if (!NT_SUCCESS(st)) return st;
    WDF_IO_QUEUE_CONFIG q;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&q,WdfIoQueueDispatchSequential);
    q.PowerManaged = WdfTrue;
    q.EvtIoDeviceControl = K60Request;
    return WdfIoQueueCreate(dev,&q,WDF_NO_OBJECT_ATTRIBUTES,WDF_NO_HANDLE);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT object, PUNICODE_STRING path)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config,K60Add);
    return WdfDriverCreate(object,path,WDF_NO_OBJECT_ATTRIBUTES,&config,WDF_NO_HANDLE);
}
