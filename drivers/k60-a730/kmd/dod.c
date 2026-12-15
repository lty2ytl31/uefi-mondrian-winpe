// SPDX-License-Identifier: GPL-2.0-only
// Fixed GOP display-only miniport. No GPU ownership or render capability.
#include "first/windows.h"
#define TAG 0x446f364b
#define W 1440u
#define H 3200u
typedef struct {
    A730_POST post;
    A730_PANEL_QUEUE queue;
    enum { Detached, Attached, Draining, Isolated } route;
    UINT32 generation;
    DXGKCB_QUERYVIDPNINTERFACE query;
    FAST_MUTEX gate;
    KEVENT available;
    BOOLEAN occupied;
    BOOLEAN started,visible,active,awake,child;
    UINT target,width,height;
} PANEL;

static NTSTATUS enter(PANEL *a)
{
    if (!a) return STATUS_INVALID_PARAMETER;
    // Never call dxgkrnl or touch pageable source data at APC_LEVEL.
    ExAcquireFastMutex(&a->gate);
    while (a->occupied) {
        ExReleaseFastMutex(&a->gate);
        NTSTATUS st=KeWaitForSingleObject(&a->available,Executive,KernelMode,FALSE,NULL);
        if (st) return st;
        ExAcquireFastMutex(&a->gate);
    }
    a->occupied=TRUE;
    KeClearEvent(&a->available);
    ExReleaseFastMutex(&a->gate);
    return STATUS_SUCCESS;
}
static NTSTATUS leave(PANEL *a,NTSTATUS st)
{
    ExAcquireFastMutex(&a->gate);
    a->occupied=FALSE;
    KeSetEvent(&a->available,IO_NO_INCREMENT,FALSE);
    ExReleaseFastMutex(&a->gate);
    return st;
}
#define LOCK(a) do { NTSTATUS lockStatus=enter(a); if(lockStatus) return lockStatus; } while(0)
#define RUN(a) do { LOCK(a); if(!(a)->started) return leave(a,STATUS_DEVICE_NOT_READY); } while(0)

#include "panel_queue.inc"
static NTSTATUS add(IN_CONST_PDEVICE_OBJECT dev, OUT_PPVOID out)
{
    if (!dev || !out) return STATUS_INVALID_PARAMETER;
    *out=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(PANEL),TAG);
    if (*out) {
        PANEL *a=*out;
        ExInitializeFastMutex(&a->gate);
        KeInitializeEvent(&a->available,SynchronizationEvent,TRUE);
    }
    return *out?STATUS_SUCCESS:STATUS_INSUFFICIENT_RESOURCES;
}
static NTSTATUS start(IN_CONST_PVOID h, IN_PDXGK_START_INFO info,
    IN_PDXGKRNL_INTERFACE dx, OUT_PULONG sources, OUT_PULONG children)
{
    PANEL *a=h;
    if (!info || !dx || !sources || !children || !dx->DxgkCbQueryVidPnInterface)
        return STATUS_INVALID_PARAMETER;
    *sources=*children=0;
    LOCK(a);
    if (a->started) return leave(a,STATUS_INVALID_DEVICE_STATE);
    if (!dx->DxgkCbGetDeviceInformation) return leave(a,STATUS_INVALID_PARAMETER);
    DXGK_DEVICE_INFO dev={0};
    NTSTATUS st=dx->DxgkCbGetDeviceInformation(dx->DeviceHandle,&dev);
    if (st) return leave(a,st);
    const CM_RESOURCE_LIST *list=dev.TranslatedResourceList;
    if (list && list->Count>1)
        return leave(a,STATUS_DEVICE_CONFIGURATION_ERROR);
    st=A730PostAcquireChecked(&a->post,dx,list && list->Count?&list->List[0].PartialResourceList:NULL);
    if (st) return leave(a,st);
    a->query=dx->DxgkCbQueryVidPnInterface;
    a->target=a->post.info.TargetId;
    if (a->target==D3DDDI_ID_UNINITIALIZED) a->target=0;
    a->post.info.TargetId=a->target;
    a->started=a->awake=a->child=TRUE;
    a->visible=a->active=FALSE;
    *sources=*children=1;
    return leave(a,STATUS_SUCCESS);
}
static NTSTATUS handoff(PVOID h,UINT target,DXGK_DISPLAY_INFORMATION *out)
{
    PANEL *a=h;
    RUN(a);
    if (!out || (target!=a->target && target!=D3DDDI_ID_UNINITIALIZED))
        return leave(a,STATUS_INVALID_PARAMETER);
    NTSTATUS st=detach(a);
    if (st) return leave(a,st);
    st=A730PostRelease(&a->post,out);
    if (!st) {
        a->started=a->active=a->visible=FALSE;
        a->query=NULL;
    }
    return leave(a,st);
}
static NTSTATUS stopDevice(IN_CONST_PVOID h)
{
    DXGK_DISPLAY_INFORMATION info;
    return handoff(h,D3DDDI_ID_UNINITIALIZED,&info);
}
static NTSTATUS removeDevice(IN_CONST_PVOID h)
{
    PANEL *a=h;
    LOCK(a);
    if (a->started || a->post.screen.pixels) return leave(a,STATUS_DEVICE_BUSY);
    leave(a,0);
    ExFreePoolWithTag(a,TAG);
    return STATUS_SUCCESS;
}
static NTSTATUS relations(IN_CONST_PVOID h,PDXGK_CHILD_DESCRIPTOR d,ULONG n)
{
    PANEL *a=h;
    RUN(a);
    if (!d || n<2*sizeof(*d)) return leave(a,STATUS_BUFFER_TOO_SMALL);
    RtlZeroMemory(d,2*sizeof(*d));
    d->ChildDeviceType=TypeVideoOutput;
    d->ChildUid=a->target;
    d->AcpiUid=a->post.info.AcpiId;
    d->ChildCapabilities.HpdAwareness=HpdAwarenessAlwaysConnected;
    d->ChildCapabilities.Type.VideoOutput.InterfaceTechnology=D3DKMDT_VOT_INTERNAL;
    d->ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness=D3DKMDT_MOA_NONE;
    return leave(a,0);
}
static NTSTATUS childStatus(IN_CONST_PVOID h,PDXGK_CHILD_STATUS s,BOOLEAN passive)
{
    (void)passive;
    PANEL *a=h;
    RUN(a);
    if (!s || s->ChildUid!=a->target) return leave(a,STATUS_INVALID_PARAMETER);
    if (s->Type!=StatusConnection) return leave(a,STATUS_NOT_SUPPORTED);
    s->HotPlug.Connected=TRUE;
    return leave(a,0);
}
static NTSTATUS descriptor(IN_CONST_PVOID h,ULONG id,PDXGK_DEVICE_DESCRIPTOR d)
{
    PANEL *a=h;
    RUN(a);
    if (!d || id!=a->target) return leave(a,STATUS_INVALID_PARAMETER);
    return leave(a,STATUS_MONITOR_NO_DESCRIPTOR);
}
static NTSTATUS power(IN_CONST_PVOID h,ULONG id,DEVICE_POWER_STATE state,POWER_ACTION action)
{
    (void)action;
    PANEL *a=h;
    RUN(a);
    if (state<PowerDeviceD0 || state>PowerDeviceD3) return leave(a,STATUS_INVALID_PARAMETER);
    if (id==DISPLAY_ADAPTER_HW_ID) a->awake=state==PowerDeviceD0;
    else if (id==a->target) a->child=state==PowerDeviceD0;
    else return leave(a,STATUS_INVALID_PARAMETER);
    return leave(a,0);
}
static NTSTATUS APIENTRY adapter(HANDLE h, IN_CONST_PDXGKARG_QUERYADAPTERINFO q)
{
    if (!h || !q || !q->pOutputData) return STATUS_INVALID_PARAMETER;
    if (q->Type==DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION) {
        if (q->OutputDataSize<sizeof(DXGK_DISPLAY_DRIVERCAPS_EXTENSION)) return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(q->pOutputData,sizeof(DXGK_DISPLAY_DRIVERCAPS_EXTENSION));
        return 0;
    }
    if (q->Type!=DXGKQAITYPE_DRIVERCAPS) return STATUS_NOT_SUPPORTED;
    DXGK_DRIVERCAPS *caps=q->pOutputData;
    if (q->OutputDataSize<sizeof(*caps)) return STATUS_BUFFER_TOO_SMALL;
    RtlZeroMemory(caps,sizeof(*caps));
    caps->SupportNonVGA=TRUE;
    caps->SupportSmoothRotation=TRUE;
    caps->WDDMVersion=DXGKDDI_WDDMv1_2;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY presentPanel(HANDLE h, IN_CONST_PDXGKARG_PRESENT_DISPLAYONLY p)
{
    PANEL *a=h;
    RUN(a);
    if (!p || p->VidPnSourceId) return leave(a,STATUS_INVALID_PARAMETER);
    if (!a->visible || !a->active || !a->awake || !a->child) return leave(a,0);
    NTSTATUS st;
    // The source can fault. Never strand the presentation lock on an
    // inaccessible source page. No pointer is retained past this call.
    __try {
        st=draw(a,p);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        st=GetExceptionCode();
    }
    return leave(a,st);
}
// Full KMD only. KMDOD has no address DDI. Never program a new physical address.
NTSTATUS APIENTRY A730SetVidPnSourceAddress(HANDLE h, IN_CONST_PDXGKARG_SETVIDPNSOURCEADDRESS p)
{
    PANEL *a=h;
    if (!a || !p || p->VidPnSourceId) return STATUS_INVALID_PARAMETER;
    if (!a->started || !a->active) return STATUS_DEVICE_NOT_READY;
    if (p->hAllocation || p->PrimarySegment || p->PrimaryAddress.QuadPart!=a->post.info.PhysicAddress.QuadPart)
        return STATUS_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}
static NTSTATUS sysEnable(PVOID h,UINT id,PDXGKARG_SYSTEM_DISPLAY_ENABLE_FLAGS flags,
                           UINT *w,UINT *height,D3DDDIFORMAT *fmt)
{
    (void)flags;
    PANEL *a=h;
    if (!a || !a->started || !w || !height || !fmt ||
        (id!=a->target && id!=D3DDDI_ID_UNINITIALIZED)) return STATUS_INVALID_PARAMETER;
    *w=W; *height=H; *fmt=a->post.info.ColorFormat;
    return 0;
}
static VOID sysWrite(PVOID h,PVOID src,UINT w,UINT height,UINT pitch,UINT x,UINT y)
{
    PANEL *a=h;
    if (!a || !a->started || !src || x>=W || y>=H || w>pitch/4 || (pitch&3)) return;
    A730_SCANOUT *s=&a->post.screen;
    for (UINT j=0;j<height && j<H-y;j++)
        for (UINT i=0;i<w && i<W-x;i++)
            s->pixels[(y+j)*(s->stride/4)+x+i]=((UINT32*)src)[(SIZE_T)j*(pitch/4)+i];
    KeMemoryBarrier();
}
static VOID reset(IN_CONST_PVOID h)
{
    PANEL *a=h;
    if (a) a->visible=FALSE;
}
static VOID unload(VOID) {}
static NTSTATUS ioRequest(IN_CONST_PVOID h,ULONG id,PVIDEO_REQUEST_PACKET p)
{
    (void)h;(void)id;(void)p;
    return STATUS_NOT_SUPPORTED;
}
static NTSTATUS queryInterface(IN_CONST_PVOID h,PQUERY_INTERFACE q)
{
    (void)h;(void)q;
    return STATUS_NOT_SUPPORTED;
}
#include "vidpn.inc"
DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver,PUNICODE_STRING path)
{
    KMDDOD_INITIALIZATION_DATA t={0};
    t.Version=DXGKDDI_INTERFACE_VERSION;
    t.DxgkDdiAddDevice=add;
    t.DxgkDdiStartDevice=start;
    t.DxgkDdiStopDevice=stopDevice;
    t.DxgkDdiRemoveDevice=removeDevice;
    t.DxgkDdiDispatchIoRequest=ioRequest;
    t.DxgkDdiQueryChildRelations=relations;
    t.DxgkDdiQueryChildStatus=childStatus;
    t.DxgkDdiQueryDeviceDescriptor=descriptor;
    t.DxgkDdiSetPowerState=power;
    t.DxgkDdiResetDevice=reset;
    t.DxgkDdiUnload=unload;
    t.DxgkDdiQueryInterface=queryInterface;
    t.DxgkDdiQueryAdapterInfo=adapter;
    t.DxgkDdiIsSupportedVidPn=supported;
    t.DxgkDdiRecommendFunctionalVidPn=recommend;
    t.DxgkDdiEnumVidPnCofuncModality=enumerate;
    t.DxgkDdiSetVidPnSourceVisibility=visibility;
    t.DxgkDdiCommitVidPn=commit;
    t.DxgkDdiUpdateActiveVidPnPresentPath=update;
    t.DxgkDdiRecommendMonitorModes=monitor;
    t.DxgkDdiQueryVidPnHWCapability=capability;
    t.DxgkDdiPresentDisplayOnly=presentPanel;
    t.DxgkDdiStopDeviceAndReleasePostDisplayOwnership=handoff;
    t.DxgkDdiSystemDisplayEnable=sysEnable;
    t.DxgkDdiSystemDisplayWrite=sysWrite;
    return DxgkInitializeDisplayOnlyDriver(driver,path,&t);
}
