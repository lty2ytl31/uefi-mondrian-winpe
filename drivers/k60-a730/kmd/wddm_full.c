// SPDX-License-Identifier: GPL-2.0-only
// Full WDDM 2.0 render + video memory management + display miniport for K60 Adreno 730.
#include "wddm_render.h"

#define W 1440u
#define H 3200u

typedef struct {
    A730_POST post;
    DXGKCB_QUERYVIDPNINTERFACE query;
    DXGKCB_NOTIFY_INTERRUPT notifyInterrupt;
    DXGKCB_NOTIFY_DPC notifyDpc;
    DXGKCB_QUEUE_DPC queueDpc;
    FAST_MUTEX gate;
    KEVENT available;
    BOOLEAN occupied;
    BOOLEAN started, visible, active, awake, child, inReset, vsyncEnabled;
    UINT target, width, height;
    UINT activeAllocations, activeResources, activeDevices, activeContexts;
    K60_PROCESS *processes;
    K60_CONTEXT *contexts;
    UINT32 *host;
    UINT hostCount;
    UINT resetCount;
    volatile LONG submittedFence[K60_WDDM_NODES];
    volatile LONG completedFence[K60_WDDM_NODES];
    volatile LONG lastCompletedFence;
    UINT preemptedFence[K60_WDDM_NODES];
    const K60_ALLOC *scanoutAlloc;
    UINT scanoutSegment;
    PHYSICAL_ADDRESS scanoutAddress;
} WDDM_ADAPTER;

// Alias so vidpn.inc compiles cleanly against WDDM_ADAPTER.
typedef WDDM_ADAPTER PANEL;

static NTSTATUS enter(WDDM_ADAPTER *a)
{
    if (!a) return STATUS_INVALID_PARAMETER;
    ExAcquireFastMutex(&a->gate);
    while (a->occupied) {
        ExReleaseFastMutex(&a->gate);
        NTSTATUS st = KeWaitForSingleObject(&a->available, Executive, KernelMode, FALSE, NULL);
        if (st) return st;
        ExAcquireFastMutex(&a->gate);
    }
    a->occupied = TRUE;
    KeClearEvent(&a->available);
    ExReleaseFastMutex(&a->gate);
    return STATUS_SUCCESS;
}

static NTSTATUS leave(WDDM_ADAPTER *a, NTSTATUS st)
{
    ExAcquireFastMutex(&a->gate);
    a->occupied = FALSE;
    KeSetEvent(&a->available, IO_NO_INCREMENT, FALSE);
    ExReleaseFastMutex(&a->gate);
    return st;
}

#define LOCK(a) do { NTSTATUS lockStatus = enter(a); if (lockStatus) return lockStatus; } while (0)
#define RUN(a) do { LOCK(a); if (!(a)->started) return leave(a, STATUS_DEVICE_NOT_READY); } while (0)

static NTSTATUS add(IN_CONST_PDEVICE_OBJECT dev, OUT_PPVOID out)
{
    if (!dev || !out) return STATUS_INVALID_PARAMETER;
    *out = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(WDDM_ADAPTER), K60_WDDM_TAG);
    if (*out) {
        WDDM_ADAPTER *a = *out;
        ExInitializeFastMutex(&a->gate);
        KeInitializeEvent(&a->available, SynchronizationEvent, TRUE);
    }
    return *out ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static NTSTATUS start(IN_CONST_PVOID h, IN_PDXGK_START_INFO info,
                      IN_PDXGKRNL_INTERFACE dx, OUT_PULONG sources, OUT_PULONG children)
{
    WDDM_ADAPTER *a = h;
    if (!info || !dx || !sources || !children || !dx->DxgkCbQueryVidPnInterface)
        return STATUS_INVALID_PARAMETER;
    *sources = *children = 0;
    LOCK(a);
    if (a->started) return leave(a, STATUS_INVALID_DEVICE_STATE);
    if (!dx->DxgkCbGetDeviceInformation) return leave(a, STATUS_INVALID_PARAMETER);
    DXGK_DEVICE_INFO dev = {0};
    NTSTATUS st = dx->DxgkCbGetDeviceInformation(dx->DeviceHandle, &dev);
    if (st) return leave(a, st);
    const CM_RESOURCE_LIST *list = dev.TranslatedResourceList;
    if (list && list->Count > 1) return leave(a, STATUS_DEVICE_CONFIGURATION_ERROR);
    st = A730PostAcquireChecked(&a->post, dx, list && list->Count ? &list->List[0].PartialResourceList : NULL);
    if (st) return leave(a, st);
    a->query = dx->DxgkCbQueryVidPnInterface;
    a->notifyInterrupt = dx->DxgkCbNotifyInterrupt;
    a->notifyDpc = dx->DxgkCbNotifyDpc;
    a->queueDpc = dx->DxgkCbQueueDpc;
    a->target = a->post.info.TargetId;
    if (a->target == D3DDDI_ID_UNINITIALIZED) a->target = 0;
    a->post.info.TargetId = a->target;
    a->scanoutAddress = a->post.info.PhysicAddress;
    a->started = a->awake = a->child = TRUE;
    a->visible = a->active = a->inReset = FALSE;
    *sources = *children = 1;
    return leave(a, STATUS_SUCCESS);
}

static NTSTATUS handoff(PVOID h, UINT target, DXGK_DISPLAY_INFORMATION *out)
{
    WDDM_ADAPTER *a = h;
    RUN(a);
    if (!out || (target != a->target && target != D3DDDI_ID_UNINITIALIZED))
        return leave(a, STATUS_INVALID_PARAMETER);
    if (a->processes || a->host || a->activeDevices || a->activeContexts || a->activeAllocations || a->activeResources)
        return leave(a, STATUS_DEVICE_BUSY);
    NTSTATUS st = A730PostRelease(&a->post, out);
    if (!st) {
        a->started = a->active = a->visible = FALSE;
        a->query = NULL;
        a->notifyInterrupt = NULL;
        a->notifyDpc = NULL;
        a->queueDpc = NULL;
        a->scanoutAlloc = NULL;
    }
    return leave(a, st);
}

static NTSTATUS stopDevice(IN_CONST_PVOID h)
{
    DXGK_DISPLAY_INFORMATION info;
    return handoff(h, D3DDDI_ID_UNINITIALIZED, &info);
}

static NTSTATUS removeDevice(IN_CONST_PVOID h)
{
    WDDM_ADAPTER *a = h;
    LOCK(a);
    if (a->started || a->post.screen.pixels || a->activeDevices || a->activeAllocations)
        return leave(a, STATUS_DEVICE_BUSY);
    leave(a, 0);
    ExFreePoolWithTag(a, K60_WDDM_TAG);
    return STATUS_SUCCESS;
}

static NTSTATUS relations(IN_CONST_PVOID h, PDXGK_CHILD_DESCRIPTOR d, ULONG n)
{
    WDDM_ADAPTER *a = h;
    RUN(a);
    if (!d || n < 2 * sizeof(*d)) return leave(a, STATUS_BUFFER_TOO_SMALL);
    RtlZeroMemory(d, 2 * sizeof(*d));
    d->ChildDeviceType = TypeVideoOutput;
    d->ChildUid = a->target;
    d->AcpiUid = a->post.info.AcpiId;
    d->ChildCapabilities.HpdAwareness = HpdAwarenessAlwaysConnected;
    d->ChildCapabilities.Type.VideoOutput.InterfaceTechnology = D3DKMDT_VOT_INTERNAL;
    d->ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = D3DKMDT_MOA_NONE;
    return leave(a, STATUS_SUCCESS);
}

static NTSTATUS childStatus(IN_CONST_PVOID h, PDXGK_CHILD_STATUS s, BOOLEAN passive)
{
    (void)passive;
    WDDM_ADAPTER *a = h;
    RUN(a);
    if (!s || s->ChildUid != a->target) return leave(a, STATUS_INVALID_PARAMETER);
    if (s->Type != StatusConnection) return leave(a, STATUS_NOT_SUPPORTED);
    s->HotPlug.Connected = TRUE;
    return leave(a, STATUS_SUCCESS);
}

static NTSTATUS descriptor(IN_CONST_PVOID h, ULONG id, PDXGK_DEVICE_DESCRIPTOR d)
{
    WDDM_ADAPTER *a = h;
    RUN(a);
    if (!d || id != a->target) return leave(a, STATUS_INVALID_PARAMETER);
    return leave(a, STATUS_MONITOR_NO_DESCRIPTOR);
}

static NTSTATUS power(IN_CONST_PVOID h, ULONG id, DEVICE_POWER_STATE state, POWER_ACTION action)
{
    (void)action;
    WDDM_ADAPTER *a = h;
    RUN(a);
    if (state < PowerDeviceD0 || state > PowerDeviceD3) return leave(a, STATUS_INVALID_PARAMETER);
    if (id == DISPLAY_ADAPTER_HW_ID) a->awake = state == PowerDeviceD0;
    else if (id == a->target) a->child = state == PowerDeviceD0;
    else return leave(a, STATUS_INVALID_PARAMETER);
    return leave(a, STATUS_SUCCESS);
}

static NTSTATUS sysEnable(PVOID h, UINT id, PDXGKARG_SYSTEM_DISPLAY_ENABLE_FLAGS flags,
                          UINT *w, UINT *height, D3DDDIFORMAT *fmt)
{
    (void)flags;
    WDDM_ADAPTER *a = h;
    if (!a || !a->started || !w || !height || !fmt ||
        (id != a->target && id != D3DDDI_ID_UNINITIALIZED)) return STATUS_INVALID_PARAMETER;
    *w = W; *height = H; *fmt = a->post.info.ColorFormat;
    return STATUS_SUCCESS;
}

static VOID sysWrite(PVOID h, PVOID src, UINT w, UINT height, UINT pitch, UINT x, UINT y)
{
    WDDM_ADAPTER *a = h;
    if (!a || !a->started || !src || x >= W || y >= H || w > pitch / 4 || (pitch & 3)) return;
    A730_SCANOUT *s = &a->post.screen;
    for (UINT j = 0; j < height && j < H - y; j++)
        for (UINT i = 0; i < w && i < W - x; i++)
            s->pixels[(y + j) * (s->stride / 4) + x + i] = ((UINT32 *)src)[(SIZE_T)j * (pitch / 4) + i];
    KeMemoryBarrier();
}

static VOID reset(IN_CONST_PVOID h)
{
    WDDM_ADAPTER *a = h;
    if (a) a->visible = FALSE;
}

static VOID unload(VOID) {}

static NTSTATUS ioRequest(IN_CONST_PVOID h, ULONG id, PVIDEO_REQUEST_PACKET p)
{
    (void)h; (void)id; (void)p;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS queryInterface(IN_CONST_PVOID h, PQUERY_INTERFACE q)
{
    (void)h; (void)q;
    return STATUS_NOT_SUPPORTED;
}

#include "vidpn.inc"
#include "wddm_va.inc"
#include "wddm_mem.inc"
#include "wddm_sched.inc"

DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING path)
{
    DRIVER_INITIALIZATION_DATA t = {0};
    t.Version = DXGKDDI_INTERFACE_VERSION_WDDM2_0;
    t.DxgkDdiAddDevice = add;
    t.DxgkDdiStartDevice = start;
    t.DxgkDdiStopDevice = stopDevice;
    t.DxgkDdiRemoveDevice = removeDevice;
    t.DxgkDdiDispatchIoRequest = ioRequest;
    t.DxgkDdiInterruptRoutine = wddmInterrupt;
    t.DxgkDdiDpcRoutine = wddmDpc;
    t.DxgkDdiQueryChildRelations = relations;
    t.DxgkDdiQueryChildStatus = childStatus;
    t.DxgkDdiQueryDeviceDescriptor = descriptor;
    t.DxgkDdiSetPowerState = power;
    t.DxgkDdiResetDevice = reset;
    t.DxgkDdiUnload = unload;
    t.DxgkDdiQueryInterface = queryInterface;
    t.DxgkDdiControlEtwLogging = NULL;
    t.DxgkDdiQueryAdapterInfo = wddmQueryAdapterInfo;
    t.DxgkDdiCreateDevice = wddmCreateDevice;
    t.DxgkDdiCreateAllocation = wddmCreateAllocation;
    t.DxgkDdiDestroyAllocation = wddmDestroyAllocation;
    t.DxgkDdiDescribeAllocation = wddmDescribeAllocation;
    t.DxgkDdiGetStandardAllocationDriverData = wddmGetStandardAlloc;
    t.DxgkDdiAcquireSwizzlingRange = wddmAcqSwizzle;
    t.DxgkDdiReleaseSwizzlingRange = wddmRelSwizzle;
    t.DxgkDdiPatch = wddmPatch;
    t.DxgkDdiSubmitCommand = wddmSubmitCommand;
    t.DxgkDdiPreemptCommand = wddmPreemptCommand;
    t.DxgkDdiBuildPagingBuffer = wddmBuildPagingBuffer;
    t.DxgkDdiSetPalette = wddmSetPalette;
    t.DxgkDdiSetPointerPosition = wddmSetPointerPosition;
    t.DxgkDdiSetPointerShape = wddmSetPointerShape;
    t.DxgkDdiResetFromTimeout = wddmResetFromTimeout;
    t.DxgkDdiRestartFromTimeout = wddmRestartFromTimeout;
    t.DxgkDdiEscape = wddmEscape;
    t.DxgkDdiCollectDbgInfo = wddmCollectDbgInfo;
    t.DxgkDdiQueryCurrentFence = wddmQueryCurrentFence;
    t.DxgkDdiIsSupportedVidPn = supported;
    t.DxgkDdiRecommendFunctionalVidPn = recommend;
    t.DxgkDdiEnumVidPnCofuncModality = enumerate;
    t.DxgkDdiSetVidPnSourceAddress = wddmSetVidPnSourceAddress;
    t.DxgkDdiSetVidPnSourceVisibility = visibility;
    t.DxgkDdiCommitVidPn = commit;
    t.DxgkDdiUpdateActiveVidPnPresentPath = update;
    t.DxgkDdiRecommendMonitorModes = monitor;
    t.DxgkDdiRecommendVidPnTopology = wddmRecommendTopology;
    t.DxgkDdiGetScanLine = wddmGetScanLine;
    t.DxgkDdiControlInterrupt = wddmControlInterrupt;
    t.DxgkDdiDestroyDevice = wddmDestroyDevice;
    t.DxgkDdiOpenAllocation = wddmOpenAllocation;
    t.DxgkDdiCloseAllocation = wddmCloseAllocation;
    t.DxgkDdiRender = wddmRender;
    t.DxgkDdiPresent = wddmPresent;
    t.DxgkDdiCreateContext = wddmCreateContext;
    t.DxgkDdiDestroyContext = wddmDestroyContext;
    t.DxgkDdiQueryVidPnHWCapability = capability;
    t.DxgkDdiStopDeviceAndReleasePostDisplayOwnership = handoff;
    t.DxgkDdiSystemDisplayEnable = sysEnable;
    t.DxgkDdiSystemDisplayWrite = sysWrite;
    t.DxgkDdiCreateProcess=createProcess;
    t.DxgkDdiDestroyProcess=destroyProcess;
    t.DxgkDdiSetRootPageTable=setRoot;
    t.DxgkDdiGetRootPageTableSize=rootSize;
    t.DxgkDdiMapCpuHostAperture=mapHost;
    t.DxgkDdiUnmapCpuHostAperture=unmapHost;
    return DxgkInitialize(driver, path, &t);
}
