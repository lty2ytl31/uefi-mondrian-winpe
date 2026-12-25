// SPDX-License-Identifier: BSD-2-Clause-Patent
// K60 ARM64 Storport miniport. Cold boot and ScsiStopAdapter only.
// No dump/hibernation stack, ScsiRestartAdapter or runtime power transitions.
#include <ntddk.h>
#include <storport.h>
#include "scsi.h"

#define MONDRIAN_UFS 0x01d84000ULL
#define MONDRIAN_LEN 0x15000u
#define QEMU_PCI_ID  0x00131b36u
#define K60_DEPTH    8u

typedef struct {
    struct k60_hci host;
    PUCHAR regs;
    PSCSI_REQUEST_BLOCK current;
    PSCSI_REQUEST_BLOCK wait[K60_DEPTH];
    unsigned head, queued;
    BOOLEAN model;
    UCHAR probe[K60_PROBE_BYTES];
} K60_ADAPTER;

static k60_u32 ReadReg(void *ctx, k60_u32 offset)
{
    K60_ADAPTER *a = ctx;
    return StorPortReadRegisterUlong(a,(PULONG)(a->regs+offset));
}

static void WriteReg(void *ctx, k60_u32 offset, k60_u32 value)
{
    K60_ADAPTER *a = ctx;
    StorPortWriteRegisterUlong(a,(PULONG)(a->regs+offset),value);
}

static void Stall(void *ctx, k60_u32 us)
{
    UNREFERENCED_PARAMETER(ctx);
    StorPortStallExecution(us);
}

static void Fence(void *ctx)
{
    UNREFERENCED_PARAMETER(ctx);
    KeMemoryBarrier();
}

static BOOLEAN MatchController(K60_ADAPTER *a, PPORT_CONFIGURATION_INFORMATION c,
                               ACCESS_RANGE *range)
{
    if (!range->RangeInMemory || range->RangeLength < 0x100 ||
        range->RangeStart.QuadPart <= 0) return FALSE;
    if (range->RangeStart.QuadPart == MONDRIAN_UFS &&
        range->RangeLength == MONDRIAN_LEN) {
        a->model = FALSE;
        return TRUE;
    }
    if (c->AdapterInterfaceType == PCIBus) {
        ULONG id = 0;
        if (StorPortGetBusData(a,PCIConfiguration,c->SystemIoBusNumber,
                c->SlotNumber,&id,sizeof(id)) != sizeof(id) || id != QEMU_PCI_ID)
            return FALSE;
        a->model = TRUE;
        return TRUE;
    }
    return FALSE;
}

static ULONG K60Find(PVOID extension, PVOID context, PVOID bus, PCHAR argument,
                     PPORT_CONFIGURATION_INFORMATION c, PBOOLEAN again)
{
    K60_ADAPTER *a = extension;
    struct k60_hci *h = &a->host;
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(bus);
    UNREFERENCED_PARAMETER(argument);
    UNREFERENCED_PARAMETER(again);
    if (!c || !c->AccessRanges || !c->NumberOfAccessRanges ||
        c->DumpMode || h->failed || h->owned || a->current) return SP_RETURN_BAD_CONFIG;
    ACCESS_RANGE *range = &(*c->AccessRanges)[0];
    if (!MatchController(a,c,range)) return SP_RETURN_NOT_FOUND;
    c->NumberOfBuses = 1;
    c->InitiatorBusId[0] = (CCHAR)-1;
    c->MaximumNumberOfTargets = 1;
    c->MaximumNumberOfLogicalUnits = 1;
    c->MaximumTransferLength = H_MAX;
    c->NumberOfPhysicalBreaks = H_MAX / PAGE_SIZE + 1;
    c->AlignmentMask = 3;
    c->Dma64BitAddresses = SCSI_DMA64_MINIPORT_SUPPORTED;
    c->MapBuffers = STOR_MAP_ALL_BUFFERS_INCLUDING_READ_WRITE;
    c->CachesData = TRUE;
    c->SynchronizationModel = StorSynchronizeHalfDuplex;
    c->MaxNumberOfIO = K60_DEPTH;
    c->MaxIOsPerLun = K60_DEPTH;
    c->InitialLunQueueDepth = K60_DEPTH;
    c->SrbType = SRB_TYPE_SCSI_REQUEST_BLOCK;
    c->AddressType = 0;
    a->regs = StorPortGetDeviceBase(a,c->AdapterInterfaceType,c->SystemIoBusNumber,
                                    range->RangeStart,range->RangeLength,FALSE);
    if (!a->regs) return SP_RETURN_ERROR;
    PUCHAR common = StorPortGetUncachedExtension(a,c,H_BYTES);
    if (!common) goto fail;
    ULONG contiguous = 0;
    STOR_PHYSICAL_ADDRESS addr = StorPortGetPhysicalAddress(a,NULL,common,&contiguous);
    if (!addr.QuadPart || (addr.QuadPart & 1023) || !contiguous) goto fail;
    // A port may report contiguity only to the next page boundary.
    for (ULONG i = contiguous; i < H_BYTES;) {
        ULONG length = 0;
        STOR_PHYSICAL_ADDRESS next = StorPortGetPhysicalAddress(a,NULL,common+i,&length);
        if (!length || next.QuadPart != addr.QuadPart+i) goto fail;
        if (length >= H_BYTES-i) break;
        i += length;
    }
    h->ctx = a;
    h->read = ReadReg;
    h->write = WriteReg;
    h->stall = Stall;
    h->fence = Fence;
    h->dma = common;
    h->bus = (k60_u64)addr.QuadPart;
    if (h_claim(h,a->model) != H_OK || h_probe(h,a->probe) != H_OK) {
        StorPortLogError(a,NULL,0,0,0,SP_INTERNAL_ADAPTER_ERROR,0x6000+h->last_error);
        if (h_stop(h)!=H_OK) {
            // Never free a buffer or unmap live registers on failed quiesce.
            StorPortLogError(a,NULL,0,0,0,SP_INTERNAL_ADAPTER_ERROR,0x6100+h->last_error);
            return SP_RETURN_ERROR;
        }
        goto fail;
    }
    return SP_RETURN_FOUND;
fail:
    StorPortFreeDeviceBase(a,a->regs);
    a->regs = NULL;
    return SP_RETURN_ERROR;
}

static BOOLEAN K60Initialize(PVOID extension)
{
    K60_ADAPTER *a = extension;
    struct k60_hci *h = &a->host;
    if (!h->owned || !a->regs) return FALSE;
    if (h->failed || h->pending || h_read(h,H_DB) || h_read(h,H_TASK_DB) ||
        (h_read(h,H_IS) & H_ERRORS)) goto failed;
    h_write(h,H_IS,H_COMPLETE);
    // Crypto Engine Fatal Error is reserved when CAP.CS is not present.
    ULONG mask = h_read(h,H_CAP) & (1u << 28) ? H_IRQ : H_IRQ & ~H_CRYPTO;
    h_write(h,H_IE,mask);
    if ((h_read(h,H_IE) & mask) != mask) goto failed;
    h->writable = 1;
    return TRUE;
failed:
    h_latch(h,H_OWNER);
    if (h_stop(h)!=H_OK)
        StorPortLogError(a,NULL,0,0,0,SP_INTERNAL_ADAPTER_ERROR,0x6100+h->last_error);
    return FALSE;
}

static BOOLEAN Complete(K60_ADAPTER *a, PSCSI_REQUEST_BLOCK s, UCHAR status, ULONG bytes)
{
    s->DataTransferLength = bytes;
    s->SrbStatus = status;
    StorPortNotification(RequestComplete,a,s);
    return TRUE;
}

static BOOLEAN Sense(K60_ADAPTER *a, PSCSI_REQUEST_BLOCK s, UCHAR key, UCHAR asc,
                     UCHAR ascq)
{
    UCHAR status = SRB_STATUS_ERROR;
    s->ScsiStatus = 2;
    if (s->SenseInfoBuffer && s->SenseInfoBufferLength >= 18 &&
        !(s->SrbFlags & SRB_FLAGS_DISABLE_AUTOSENSE)) {
        PUCHAR sense = s->SenseInfoBuffer;
        for (unsigned i=0; i<18; i++) sense[i] = 0;
        sense[0] = 0x70;
        sense[2] = key;
        sense[7] = 10;
        sense[12] = asc;
        sense[13] = ascq;
        s->SenseInfoBufferLength = 18;
        status |= SRB_STATUS_AUTOSENSE_VALID;
    }
    return Complete(a,s,status,0);
}

static BOOLEAN Dispatch(K60_ADAPTER *a, PSCSI_REQUEST_BLOCK s)
{
    struct k60_hci *h = &a->host;
    struct k60_command cmd = {0};
    if (!s) return FALSE;
    if (s->Function == SRB_FUNCTION_POWER || s->Function == SRB_FUNCTION_PNP) {
        // Storport owns device power policy. Do not forward a power CDB.
        return Complete(a,s,SRB_STATUS_SUCCESS,0);
    }
    if (s->Function != SRB_FUNCTION_EXECUTE_SCSI &&
        s->Function != SRB_FUNCTION_FLUSH && s->Function != SRB_FUNCTION_SHUTDOWN)
        return Complete(a,s,SRB_STATUS_INVALID_REQUEST,0);
    s->ScsiStatus = 0;
    if (s->PathId || s->TargetId || s->Lun) return Complete(a,s,SRB_STATUS_NO_DEVICE,0);
    if (!h->owned || h->failed || !h->writable)
        return Complete(a,s,SRB_STATUS_NO_HBA,0);
    if (s->Function == SRB_FUNCTION_EXECUTE_SCSI) {
        ULONG flags = s->SrbFlags & SRB_FLAGS_UNSPECIFIED_DIRECTION;
        if ((s->DataTransferLength && !s->DataBuffer) || flags == SRB_FLAGS_UNSPECIFIED_DIRECTION)
            return Sense(a,s,5,0x24,0);
        k60_scsi(h->layout,&cmd,s->Cdb,s->CdbLength,s->DataTransferLength,
                 flags == SRB_FLAGS_DATA_IN ? K_IN : flags == SRB_FLAGS_DATA_OUT ? K_OUT : K_NONE);
    } else {
        cmd.kind = K_FLUSH;
    }
    if (cmd.kind == K_REJECT) return Sense(a,s,(UCHAR)cmd.key,(UCHAR)cmd.asc,0);
    if (cmd.kind == K_DATA) {
        if (cmd.bytes) StorPortMoveMemory(s->DataBuffer,cmd.response,cmd.bytes);
        return Complete(a,s,cmd.bytes == s->DataTransferLength ?
                        SRB_STATUS_SUCCESS : SRB_STATUS_DATA_OVERRUN,cmd.bytes);
    }
    a->current = s;
    unsigned op = cmd.kind == K_READ ? 0x28 : cmd.kind == K_WRITE ? 0x2a : 0x35;
    if (h_start(h,op,cmd.lba,cmd.count,cmd.fua,s->DataBuffer) != H_OK) {
        a->current = NULL;
        return Sense(a,s,4,0x44,0);
    }
    return TRUE;
}

// Storport accepts multiple tagged SRBs. Serialize media accesses at the
// one DMA slot, preserving submission order including FUA and cache flushes.
static void Pump(K60_ADAPTER *a)
{
    while (!a->current && a->queued) {
        PSCSI_REQUEST_BLOCK next = a->wait[a->head];
        a->wait[a->head] = NULL;
        a->head = (a->head+1) % K60_DEPTH;
        a->queued--;
        Dispatch(a,next);
    }
}

static BOOLEAN K60Start(PVOID extension, PSCSI_REQUEST_BLOCK s)
{
    K60_ADAPTER *a = extension;
    if (!s) return FALSE;
    if (a->queued + (a->current != NULL) >= K60_DEPTH)
        return Complete(a,s,SRB_STATUS_BUSY,0);
    a->wait[(a->head+a->queued) % K60_DEPTH] = s;
    a->queued++;
    Pump(a);
    return TRUE;
}

// Half duplex serializes StartIo, Interrupt and reset. Never retain an SRB
// or its buffer after reporting RequestComplete, even on controller loss.
static BOOLEAN K60Interrupt(PVOID extension)
{
    K60_ADAPTER *a = extension;
    struct k60_hci *h = &a->host;
    if (!h->owned || !a->regs) return FALSE;
    ULONG irq = h_read(h,H_IS) & H_IRQ;
    if (!irq) return FALSE;
    PSCSI_REQUEST_BLOCK s = a->current;
    if (!s) {
        if (irq & H_ERRORS) h_latch(h,H_FAULT);
        h_write(h,H_IS,irq);
        return TRUE;
    }
    int rc = h_finish(h,s->DataBuffer);
    if (rc == H_BUSY) {
        // A completion raced a stale interrupt. Acknowledge, recheck to
        // avoid losing an edge, and leave an active command with Storport.
        h_write(h,H_IS,H_COMPLETE);
        rc = h_finish(h,s->DataBuffer);
        if (rc == H_BUSY) return TRUE;
    }
    a->current = NULL;
    if (irq & H_ERRORS) h_write(h,H_IS,irq);
    if (rc == H_OK) Complete(a,s,SRB_STATUS_SUCCESS,h->length);
    else if (rc == H_CHECK && h->sense)
        Sense(a,s,(UCHAR)h->sense,(UCHAR)h->asc,(UCHAR)h->ascq);
    else Sense(a,s,4,0x44,0);
    Pump(a);
    return TRUE;
}

static BOOLEAN K60Reset(PVOID extension, ULONG path)
{
    K60_ADAPTER *a = extension;
    if (path || !a->regs) return FALSE;
    // Never reissue a write whose completion is unknown. Only the dedicated
    // common buffer can still be a DMA target, never an OS request buffer.
    h_latch(&a->host,H_DEADLINE);
    a->current = NULL;
    a->head = a->queued = 0;
    for (unsigned i=0; i<K60_DEPTH; i++) a->wait[i] = NULL;
    StorPortCompleteRequest(a,0,0,0,SRB_STATUS_BUS_RESET);
    return h_stop(&a->host) == H_OK;
}

static SCSI_ADAPTER_CONTROL_STATUS K60Control(PVOID extension,
                  SCSI_ADAPTER_CONTROL_TYPE type, PVOID arg)
{
    K60_ADAPTER *a = extension;
    if (type == ScsiQuerySupportedControlTypes && arg) {
        PSCSI_SUPPORTED_CONTROL_TYPE_LIST list = arg;
        if (list->MaxControlType > ScsiStopAdapter)
            list->SupportedTypeList[ScsiStopAdapter] = TRUE;
        return ScsiAdapterControlSuccess;
    }
    if (type == ScsiStopAdapter && !a->current && !a->queued && h_stop(&a->host) == H_OK)
        return ScsiAdapterControlSuccess;
    return ScsiAdapterControlUnsuccessful;
}

ULONG DriverEntry(PVOID object, PVOID path)
{
    HW_INITIALIZATION_DATA init = {0};
    init.HwInitializationDataSize = sizeof(init);
    init.AdapterInterfaceType = PCIBus;
    init.FeatureSupport = STOR_FEATURE_SET_ADAPTER_INTERFACE_TYPE |
                          STOR_FEATURE_ADAPTER_NOT_REQUIRE_IO_PORT;
    init.HwFindAdapter = K60Find;
    init.HwInitialize = K60Initialize;
    init.HwStartIo = K60Start;
    init.HwInterrupt = K60Interrupt;
    init.HwResetBus = K60Reset;
    init.HwAdapterControl = K60Control;
    init.NumberOfAccessRanges = 1;
    init.DeviceExtensionSize = sizeof(K60_ADAPTER);
    init.MapBuffers = STOR_MAP_ALL_BUFFERS_INCLUDING_READ_WRITE;
    init.NeedPhysicalAddresses = TRUE;
    init.TaggedQueuing = TRUE;
    init.MultipleRequestPerLu = TRUE;
    init.AutoRequestSense = TRUE;
    init.SrbTypeFlags = SRB_TYPE_FLAG_SCSI_REQUEST_BLOCK;
    init.AddressTypeFlags = ADDRESS_TYPE_FLAG_BTL8;
    return StorPortInitialize(object,path,&init,NULL);
}
