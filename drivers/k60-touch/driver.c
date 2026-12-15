// SPDX-License-Identifier: GPL-2.0-only
// K60 only. Passive sequential queue. No bus, address or pin IOCTLs.
#include <ntddk.h>
#include <wdf.h>
#include "protocol.h"

enum { MISO,MOSI,SCK,CS,RESET,IRQ,AVDD,NPINS };
static const GUID iface=GT_GUID;
static const ULONG bases[]={0xf110000,0xf147000,0x17a20000};
static const ULONG sizes[]={0x6000,0x1000,0x2000};
typedef struct {
    volatile ULONG *win[3];
    ULONG cfg[NPINS], latch[NPINS];
    struct gt gt;
    struct gt_bus bus;
    ULONG poll,bad,reset_count,rail;
    ULONGLONG last;
    BOOLEAN saved,uncertain;
} PANEL;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(PANEL,Panel)
DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD TouchAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE TouchPrepare;
EVT_WDF_DEVICE_RELEASE_HARDWARE TouchRelease;
EVT_WDF_DEVICE_D0_ENTRY TouchEnter;
EVT_WDF_DEVICE_D0_EXIT TouchExit;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL TouchRead;

static volatile ULONG *pin(PANEL *p,unsigned n)
{
    return n==AVDD?p->win[1]:p->win[0]+n*1024;
}
static unsigned get(PANEL *p,unsigned n)
{
    return READ_REGISTER_ULONG(pin(p,n)+1)&1;
}
static void set(PANEL *p,unsigned n,unsigned v)
{
    WRITE_REGISTER_ULONG(pin(p,n)+1,v?2:0);
}
static void sleep_ms(void *cookie,unsigned ms)
{
    (void)cookie;
    LARGE_INTEGER delay;
    delay.QuadPart=-10000LL*ms;
    KeDelayExecutionThread(KernelMode,FALSE,&delay);
}
static int mode(PANEL *p,unsigned n,ULONG value)
{
    volatile ULONG *a=pin(p,n);
    WRITE_REGISTER_ULONG(a,(p->cfg[n]&~1023u)|value);
    return (READ_REGISTER_ULONG(a)&1023)==value;
}
static void restore(PANEL *p)
{
    if (!p->saved) return;
    // Deassert CS, never drive MISO or the interrupt line.
    set(p,CS,1);
    for (unsigned k=NPINS;k;k--) {
        unsigned n=k-1;
        if (!(p->cfg[n]&512)) WRITE_REGISTER_ULONG(pin(p,n),p->cfg[n]);
        if (n!=MISO && n!=IRQ) set(p,n,p->latch[n]);
        WRITE_REGISTER_ULONG(pin(p,n),p->cfg[n]);
    }
    p->saved=FALSE;
}
static int pins(PANEL *p)
{
    for (unsigned n=0;n<NPINS;n++) {
        p->cfg[n]=READ_REGISTER_ULONG(pin(p,n));
        p->latch[n]=READ_REGISTER_ULONG(pin(p,n)+1)&2;
        unsigned mux=(p->cfg[n]>>2)&15;
        if (p->cfg[n]==MAXULONG || (p->cfg[n]&(1<<12)) || mux>(unsigned)(n<=CS))
            return 0;
    }
    p->saved=TRUE;
    set(p,CS,1);
    if (!mode(p,CS,0x283) || !mode(p,MISO,0x80) || !mode(p,IRQ,0xc3)) return 0;
    set(p,SCK,0); set(p,MOSI,0);
    return mode(p,SCK,0x280) && mode(p,MOSI,0x280);
}
// QUP4 L0 MISO, L1 MOSI. SPI mode 0, MSB first. Keep CS low across
// the 32-bit address, dummy cycles and response. No clock tree or DMA.
static int transfer(void *context,uint8_t *bytes,unsigned len)
{
    PANEL *p=context;
    if (!p->saved || !len || len>1032) return 0;
    set(p,CS,0);
    for (unsigned i=0;i<len;i++) {
        unsigned tx=bytes[i],rx=0;
        for (unsigned bit=128;bit;bit>>=1) {
            set(p,MOSI,tx&bit);
            set(p,SCK,1);
            rx=(rx<<1)|get(p,MISO);
            set(p,SCK,0);
        }
        bytes[i]=(uint8_t)rx;
    }
    set(p,CS,1);
    return 1;
}
static uint32_t read_rsc(void *ctx,uint32_t off)
{
    return READ_REGISTER_ULONG(((PANEL *)ctx)->win[2]+off/4);
}
static void write_rsc(void *ctx,uint32_t off,uint32_t v)
{
    WRITE_REGISTER_ULONG(((PANEL *)ctx)->win[2]+off/4,v);
    __asm__ volatile("dsb sy" ::: "memory");
}
static void wait_tcs(void *ctx)
{
    (void)ctx;
    KeStallExecutionProcessor(5);
}
static ULONG rail_address(ULONG windows)
{
    ULONG ids[256],bytes=0,count=0,leases=0;
    UCHAR table[48];
    if (!NT_SUCCESS(ExEnumerateSystemFirmwareTables(0x41435049,ids,sizeof(ids),&bytes)) ||
        bytes>sizeof(ids) || (bytes&3)) return 0;
    for (unsigned i=0;i<bytes/4;i++) if (ids[i]==0x384d454f) count++;
    for (unsigned i=0;i<bytes/4;i++) if (ids[i]==0x5047394b) leases++;
    if (leases!=(windows==2 ? 1u : 0u)) return 0;
    if (count!=1 || !NT_SUCCESS(ExGetSystemFirmwareTable(0x41435049,0x384d454f,
                                     table,sizeof(table),&bytes))) return 0;
    return gt_rail(table,bytes);
}
static void unmap(PANEL *p)
{
    p->rail=0;
    for (unsigned i=0;i<3;i++) {
        if (p->win[i]) MmUnmapIoSpace((PVOID)p->win[i],sizes[i]);
        p->win[i]=NULL;
    }
}
NTSTATUS TouchPrepare(WDFDEVICE dev,WDFCMRESLIST raw,WDFCMRESLIST translated)
{
    PANEL *p=Panel(dev);
    ULONG seen=0;
    ULONG windows=raw ? WdfCmResourceListGetCount(raw) : 0;
    if ((windows!=2 && windows!=3) || !translated || p->win[0] ||
        WdfCmResourceListGetCount(translated)!=windows) return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (ULONG i=0;i<windows;i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r=WdfCmResourceListGetDescriptor(raw,i);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR t=WdfCmResourceListGetDescriptor(translated,i);
        if (!r || !t || r->Type!=CmResourceTypeMemory || t->Type!=r->Type ||
            r->ShareDisposition!=CmResourceShareDeviceExclusive ||
            t->ShareDisposition!=r->ShareDisposition ||
            ((r->Flags|t->Flags)&(CM_RESOURCE_MEMORY_READ_ONLY|CM_RESOURCE_MEMORY_WRITE_ONLY)) ||
            r->u.Memory.Start.QuadPart!=t->u.Memory.Start.QuadPart ||
            r->u.Memory.Length!=t->u.Memory.Length) return STATUS_DEVICE_CONFIGURATION_ERROR;
        for (ULONG j=0;j<3;j++) if (t->u.Memory.Start.QuadPart==bases[j] &&
            t->u.Memory.Length==sizes[j]) seen|=1u<<j;
    }
    if (seen!=(windows==2 ? 3u : 7u)) return STATUS_DEVICE_CONFIGURATION_ERROR;
    // An SSDT alone cannot attest that the target MMIO actually exists.
    // Without the K60 command DB handoff even a GPIO read can abort the CPU.
    // Keep the status interface alive and do not map or probe any aperture.
    p->rail=rail_address(windows);
    if (!p->rail) return STATUS_SUCCESS;
    for (unsigned i=0;i<windows;i++) {
        PHYSICAL_ADDRESS a;
        a.QuadPart=bases[i];
        p->win[i]=MmMapIoSpaceEx(a,sizes[i],PAGE_READWRITE|PAGE_NOCACHE);
        if (!p->win[i]) { unmap(p); return STATUS_INSUFFICIENT_RESOURCES; }
    }
    return STATUS_SUCCESS;
}
NTSTATUS TouchRelease(WDFDEVICE dev,WDFCMRESLIST list)
{
    (void)list;
    PANEL *p=Panel(dev);
    restore(p);
    unmap(p);
    return STATUS_SUCCESS;
}
static int resume_panel(PANEL *p)
{
    set(p,RESET,0);
    if (!mode(p,RESET,0x2c3)) return 0;
    sleep_ms(NULL,2);
    set(p,RESET,1);
    sleep_ms(NULL,105);
    return gt_start(&p->gt,&p->bus);
}
NTSTATUS TouchEnter(WDFDEVICE dev,WDF_POWER_DEVICE_STATE previous)
{
    (void)previous;
    PANEL *p=Panel(dev);
    if (p->saved) return STATUS_INVALID_DEVICE_STATE;
    p->bus=(struct gt_bus){p,transfer,sleep_ms};
    p->reset_count=p->bad=p->poll=0;
    p->last=0;
    p->gt.f=(struct gt_frame){.abi=GT_ABI,.state=GT_RAIL};
    if (!p->rail || p->uncertain) return STATUS_SUCCESS;
    p->gt.f.state=GT_PINS;
    if (!pins(p)) goto failed;
    // Prefer already powered, identified silicon. No rail writes on this path.
    if (gt_identify(&p->gt,&p->bus)) {
        p->gt.f.supply=1;
    } else {
        p->gt.f.state=GT_RAIL;
        if (!p->win[2]) { p->gt.f.supply=3; goto failed; }
        const struct gt_rsc r={p,read_rsc,write_rsc,wait_tcs};
        int v=gt_vote(&r,p->rail);
        if (v<=0) {p->uncertain=v<0; p->gt.f.supply=v<0?4:3; goto failed;}
        p->gt.f.supply=2;
        sleep_ms(NULL,3);
        p->gt.f.state=GT_PINS;
        set(p,RESET,0);
        if (!mode(p,RESET,0x2c3)) goto failed;
        set(p,AVDD,1);
        if (!mode(p,AVDD,0x200)) goto failed;
        sleep_ms(NULL,15);
    }
    p->gt.f.state=GT_PINS;
    if (resume_panel(p)) return STATUS_SUCCESS;
failed:
    restore(p);
    // Keep diagnostics readable and leave USB and desktop startup independent.
    return STATUS_SUCCESS;
}
NTSTATUS TouchExit(WDFDEVICE dev,WDF_POWER_DEVICE_STATE target)
{
    (void)target;
    PANEL *p=Panel(dev);
    restore(p);
    p->gt.f.state=GT_OFF;
    p->gt.f.mask=0;
    return STATUS_SUCCESS;
}
void TouchRead(WDFQUEUE queue,WDFREQUEST req,size_t outlen,size_t inlen,ULONG code)
{
    PANEL *p=Panel(WdfIoQueueGetDevice(queue));
    NTSTATUS st=STATUS_INVALID_DEVICE_REQUEST;
    struct gt_frame *f=&p->gt.f;
    PVOID out=NULL;
    if (code==GT_READ && !inlen && outlen==sizeof(*f)) {
        st=WdfRequestRetrieveOutputBuffer(req,sizeof(*f),&out,NULL);
        if (NT_SUCCESS(st)) {
            ULONG64 stamp;
            ULONGLONG now=KeQueryInterruptTimePrecise(&stamp)/10000;
            if (f->state==GT_READY && p->saved && (!get(p,IRQ) || ++p->poll>=10 || f->mask)) {
                p->poll=0;
                int rc=gt_sample(&p->gt,&p->bus);
                if (rc==2) {
                    f->state=GT_RESET; f->mask=0; ++f->seq;
                    if (++p->reset_count>3 || !resume_panel(p)) restore(p);
                } else if (rc==1) {
                    p->last=now; p->bad=0; p->reset_count=0;
                } else {
                    if (rc<0) { f->errors++; p->bad++; }
                    if (f->mask && (p->bad>=3 || now-p->last>=350)) {
                        f->mask=0; ++f->seq;
                    }
                }
            }
            RtlCopyMemory(out,f,sizeof(*f));
        }
    }
    WdfRequestCompleteWithInformation(req,st,NT_SUCCESS(st)?sizeof(*f):0);
}
NTSTATUS TouchAdd(WDFDRIVER drv,PWDFDEVICE_INIT init)
{
    (void)drv;
    WCHAR ids[256];
    ULONG n=0;
    NTSTATUS st=WdfFdoInitQueryProperty(init,DevicePropertyHardwareID,sizeof(ids),ids,&n);
    if (!NT_SUCCESS(st) || n>sizeof(ids) || n<4 || (n&1) || ids[n/2-1] || ids[n/2-2])
        return STATUS_NO_SUCH_DEVICE;
    int found=0;
    for (unsigned a=0;a<n/2-1 && ids[a];) {
        unsigned j=a;
        while (ids[j]) j++;
        if (j-a+1==RTL_NUMBER_OF(GT_HWID) &&
            RtlCompareMemory(ids+a,GT_HWID,sizeof(GT_HWID))==sizeof(GT_HWID)) found=1;
        a=j+1;
    }
    if (!found) return STATUS_NO_SUCH_DEVICE;
    WDF_PNPPOWER_EVENT_CALLBACKS e;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&e);
    e.EvtDevicePrepareHardware=TouchPrepare;
    e.EvtDeviceReleaseHardware=TouchRelease;
    e.EvtDeviceD0Entry=TouchEnter;
    e.EvtDeviceD0Exit=TouchExit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init,&e);
    WdfDeviceInitSetDeviceType(init,FILE_DEVICE_UNKNOWN);
    WdfDeviceInitSetExclusive(init,TRUE);
    WDF_OBJECT_ATTRIBUTES a;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&a,PANEL);
    a.ExecutionLevel=WdfExecutionLevelPassive;
    WDFDEVICE dev;
    st=WdfDeviceCreate(&init,&a,&dev);
    if (!NT_SUCCESS(st)) return st;
    st=WdfDeviceCreateDeviceInterface(dev,&iface,NULL);
    if (!NT_SUCCESS(st)) return st;
    WDF_IO_QUEUE_CONFIG q;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&q,WdfIoQueueDispatchSequential);
    q.PowerManaged=WdfTrue;
    q.EvtIoDeviceControl=TouchRead;
    return WdfIoQueueCreate(dev,&q,WDF_NO_OBJECT_ATTRIBUTES,WDF_NO_HANDLE);
}
NTSTATUS DriverEntry(PDRIVER_OBJECT drv,PUNICODE_STRING path)
{
    WDF_DRIVER_CONFIG c;
    WDF_DRIVER_CONFIG_INIT(&c,TouchAdd);
    return WdfDriverCreate(drv,path,WDF_NO_OBJECT_ATTRIBUTES,&c,WDF_NO_HANDLE);
}
