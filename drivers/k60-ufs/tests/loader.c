// SPDX-License-Identifier: BSD-2-Clause-Patent
// QEMU-only bridge. This PE/COFF application never runs on the K60.
// Attach no helper disk. AAVMF loads us via QEMU's kernel loader,
// then load the actual boot manager, BCD and NTFS system from UFS LUN 0.
#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Protocol/PciIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Guid/EventGroup.h>
#include "../transport.h"

static EFI_SYSTEM_TABLE *sys;
static EFI_BOOT_SERVICES *bs;
static EFI_PCI_IO_PROTOCOL *pci;
static EFI_GUID pci_id = EFI_PCI_IO_PROTOCOL_GUID;
static EFI_GUID path_id = EFI_DEVICE_PATH_PROTOCOL_GUID;
static EFI_GUID block_id = EFI_BLOCK_IO_PROTOCOL_GUID;
static EFI_GUID fs_id = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
static EFI_GUID ebs_id = EFI_EVENT_GROUP_EXIT_BOOT_SERVICES;
static struct k60_hci host;
static k60_byte scratch[K60_PROBE_BYTES];
static EFI_HANDLE handles[2];
static EFI_BLOCK_IO_MEDIA media[2];
static EFI_BLOCK_IO_PROTOCOL io[2];
static EFI_EVENT exit_event;
static VOID *mapping;
static UINTN pages;
static VOID *buffer;
static int io_error;

#pragma pack(push,1)
struct path {
    VENDOR_DEVICE_PATH root;
    UFS_DEVICE_PATH lun;
    EFI_DEVICE_PATH_PROTOCOL end;
};
static struct path paths[2];
static struct {
    VENDOR_DEVICE_PATH root;
    UFS_DEVICE_PATH lun;
    HARDDRIVE_DEVICE_PATH partition;
    EFI_DEVICE_PATH_PROTOCOL file;
    CHAR16 name[sizeof(L"\\EFI\\BOOT\\BOOTAA64.EFI")/2];
    EFI_DEVICE_PATH_PROTOCOL end;
} boot_path;
#pragma pack(pop)

static void msg(CHAR16 *text)
{
    sys->ConOut->OutputString(sys->ConOut,text);
}

static void hex(UINT64 code)
{
    CHAR16 d[19];
    for (int i = 0; i < 16; i++) d[15-i] = L"0123456789ABCDEF"[(code >> (i*4)) & 15];
    d[16] = '\r'; d[17] = '\n'; d[18] = 0;
    msg(d);
}

void *memcpy(void *d, const void *s, UINTN bytes)
{
    for (UINTN i=0; i<bytes; i++) ((UINT8 *)d)[i] = ((const UINT8 *)s)[i];
    return d;
}

void *memset(void *d, int v, UINTN bytes)
{
    for (UINTN i=0; i<bytes; i++) ((UINT8 *)d)[i] = (UINT8)v;
    return d;
}

static k60_u32 reg_read(void *ctx, k60_u32 offset)
{
    (void)ctx;
    UINT32 v = ~0u;
    if (EFI_ERROR(pci->Mem.Read(pci,EfiPciIoWidthUint32,0,offset,1,&v))) io_error = 1;
    return v;
}

static void reg_write(void *ctx, k60_u32 offset, k60_u32 v)
{
    (void)ctx;
    if (EFI_ERROR(pci->Mem.Write(pci,EfiPciIoWidthUint32,0,offset,1,&v))) io_error = 1;
}

static void stall(void *ctx, k60_u32 us)
{
    (void)ctx;
    bs->Stall(us);
}

static void barrier(void *ctx)
{
    (void)ctx;
    __asm__ volatile("dsb sy" ::: "memory");
}

static EFI_STATUS EFIAPI reset(EFI_BLOCK_IO_PROTOCOL *self, BOOLEAN ext)
{
    (void)self; (void)ext;
    return host.owned && !host.failed ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

static EFI_STATUS EFIAPI read_blocks(EFI_BLOCK_IO_PROTOCOL *self, UINT32 id,
                                      EFI_LBA lba, UINTN len, VOID *dest)
{
    EFI_BLOCK_IO_MEDIA *m = self->Media;
    if (id != m->MediaId) return EFI_MEDIA_CHANGED;
    if (!len) return EFI_SUCCESS;
    if (len % K60_BLOCK) return EFI_BAD_BUFFER_SIZE;
    if (!dest || lba > m->LastBlock || len/K60_BLOCK-1 > m->LastBlock-lba)
        return EFI_INVALID_PARAMETER;
    lba += self == &io[0] ? K60_WINDOW : K60_USER;
    while (len) {
        UINTN bytes = len < H_MAX ? len : H_MAX;
        if (h_sync(&host,0x28,(UINT32)lba,(UINT32)(bytes/K60_BLOCK),dest) != H_OK)
            return EFI_DEVICE_ERROR;
        len -= bytes;
        lba += bytes/K60_BLOCK;
        dest = (UINT8 *)dest + bytes;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI write_blocks(EFI_BLOCK_IO_PROTOCOL *self, UINT32 id,
                                      EFI_LBA lba, UINTN len, VOID *src)
{
    (void)self; (void)id; (void)lba; (void)len; (void)src;
    return EFI_WRITE_PROTECTED;
}

static EFI_STATUS EFIAPI flush(EFI_BLOCK_IO_PROTOCOL *self)
{
    (void)self;
    return EFI_SUCCESS;
}

static VOID EFIAPI exit_boot(EFI_EVENT event, VOID *ctx)
{
    (void)event; (void)ctx;
    h_stop(&host);
}

static EFI_STATUS setup(void)
{
    UINTN count;
    EFI_HANDLE *devs;
    EFI_STATUS status = bs->LocateHandleBuffer(ByProtocol,&pci_id,NULL,&count,&devs);
    if (EFI_ERROR(status)) return status;
    for (UINTN i=0; i<count; i++) {
        EFI_PCI_IO_PROTOCOL *dev;
        UINT32 id;
        if (EFI_ERROR(bs->HandleProtocol(devs[i],&pci_id,(VOID **)&dev)) ||
            EFI_ERROR(dev->Pci.Read(dev,EfiPciIoWidthUint32,0,1,&id)) ||
            id != 0x00131b36) continue;
        if (pci) return EFI_INVALID_PARAMETER;
        pci = dev;
    }
    bs->FreePool(devs);
    if (!pci) return EFI_NOT_FOUND;
    status = pci->Attributes(pci,EfiPciIoAttributeOperationEnable,
                  EFI_PCI_IO_ATTRIBUTE_MEMORY | EFI_PCI_IO_ATTRIBUTE_BUS_MASTER,NULL);
    if (EFI_ERROR(status)) return status;
    host.read = reg_read; host.write = reg_write; host.stall = stall; host.fence = barrier;
    if (h_read(&host,H_VER) != 0x410 || io_error || (h_read(&host,H_HCE) & 1))
        return EFI_UNSUPPORTED;
    h_write(&host,H_HCE,1);
    if (!(h_read(&host,H_HCS) & 8)) return EFI_NOT_READY;
    h_write(&host,0x90,0x16);
    if (!(h_read(&host,H_IS) & 0x400u) || h_read(&host,0x98)) return EFI_DEVICE_ERROR;
    h_write(&host,H_IS,0x400u);
    UINTN bytes = H_BYTES;
    pages = EFI_SIZE_TO_PAGES(bytes);
    status = pci->AllocateBuffer(pci,AllocateAnyPages,EfiBootServicesData,pages,&buffer,0);
    if (EFI_ERROR(status)) return status;
    EFI_PHYSICAL_ADDRESS bus;
    status = pci->Map(pci,EfiPciIoOperationBusMasterCommonBuffer,buffer,&bytes,&bus,&mapping);
    if (EFI_ERROR(status) || bytes != H_BYTES) return EFI_OUT_OF_RESOURCES;
    host.bus = bus; host.dma = buffer;
    if (h_claim(&host,1) || h_probe(&host,scratch) || io_error) {
        msg(L"K60 probe, sense and ASC\r\n");
        hex(host.last_error); hex(host.sense); hex(host.asc);
        h_stop(&host);
        return EFI_COMPROMISED_DATA;
    }
    return bs->CreateEventEx(EVT_NOTIFY_SIGNAL,TPL_NOTIFY,exit_boot,NULL,&ebs_id,&exit_event);
}

static EFI_STATUS publish(unsigned n)
{
    EFI_GUID vendor = {0x79da244e,0x8776,0x483f,{0x97,0x8f,0x65,0xe1,0x62,0x84,0x7a,0xd3}};
    vendor.Data1 += n;
    paths[n].root.Header = (EFI_DEVICE_PATH_PROTOCOL){HARDWARE_DEVICE_PATH,HW_VENDOR_DP,
                                                       {sizeof(VENDOR_DEVICE_PATH),0}};
    paths[n].root.Guid = vendor;
    paths[n].lun.Header = (EFI_DEVICE_PATH_PROTOCOL){MESSAGING_DEVICE_PATH,MSG_UFS_DP,
                                                       {sizeof(UFS_DEVICE_PATH),0}};
    paths[n].end = (EFI_DEVICE_PATH_PROTOCOL){END_DEVICE_PATH_TYPE,END_ENTIRE_DEVICE_PATH_SUBTYPE,{4,0}};
    media[n].MediaId = n+1;
    media[n].MediaPresent = TRUE;
    media[n].ReadOnly = TRUE;
    media[n].LogicalPartition = FALSE;
    media[n].BlockSize = K60_BLOCK;
    media[n].LastBlock = (n ? K60_BOOT_BLOCKS : K60_DISK_BLOCKS)-1;
    media[n].LogicalBlocksPerPhysicalBlock = 1;
    io[n] = (EFI_BLOCK_IO_PROTOCOL){EFI_BLOCK_IO_PROTOCOL_REVISION2,&media[n],
                                   reset,read_blocks,write_blocks,flush};
    EFI_STATUS status = bs->InstallMultipleProtocolInterfaces(&handles[n],
                          &path_id,&paths[n],&block_id,&io[n],NULL);
    if (EFI_ERROR(status)) return status;
    return bs->ConnectController(handles[n],NULL,NULL,TRUE);
}

static EFI_STATUS find_esp(void)
{
    EFI_HANDLE *list;
    UINTN count;
    EFI_STATUS s = bs->LocateHandleBuffer(ByProtocol,&fs_id,NULL,&count,&list);
    if (EFI_ERROR(s)) return s;
    unsigned hits = 0;
    for (UINTN i=0; i<count; i++) {
        EFI_DEVICE_PATH_PROTOCOL *p;
        if (EFI_ERROR(bs->HandleProtocol(list[i],&path_id,(VOID **)&p))) continue;
        if (p->Type != HARDWARE_DEVICE_PATH || p->SubType != HW_VENDOR_DP ||
            p->Length[0] != sizeof(VENDOR_DEVICE_PATH) || p->Length[1] ||
            !k60_equal((UINT8 *)p,(UINT8 *)&paths[1],sizeof(VENDOR_DEVICE_PATH))) continue;
        p = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)p + sizeof(VENDOR_DEVICE_PATH));
        if (!k60_equal((UINT8 *)p,(UINT8 *)&paths[1].lun,sizeof(UFS_DEVICE_PATH))) continue;
        p = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)p + sizeof(UFS_DEVICE_PATH));
        if (p->Type != MEDIA_DEVICE_PATH || p->SubType != MEDIA_HARDDRIVE_DP ||
            p->Length[0] != sizeof(HARDDRIVE_DEVICE_PATH) || p->Length[1]) continue;
        HARDDRIVE_DEVICE_PATH *hd = (HARDDRIVE_DEVICE_PATH *)p;
        if (hd->PartitionNumber != 1 || hd->PartitionStart != 256 ||
            hd->PartitionSize != K60_BOOT_BLOCKS-512) continue;
        boot_path.partition = *hd;
        hits++;
    }
    bs->FreePool(list);
    return hits == 1 ? EFI_SUCCESS : EFI_NOT_FOUND;
}

EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *table)
{
    sys = table;
    bs = sys->BootServices;
    msg(L"K60 UFS model 4Kn, LUN 0 only\r\n");
    EFI_STATUS s = setup();
    if (!EFI_ERROR(s)) {
        msg(L"Validated outer GPT, inner GPT, NTFS and private FAT\r\n");
        s = publish(0);
    }
    if (!EFI_ERROR(s)) s = publish(1);
    if (!EFI_ERROR(s)) s = find_esp();
    if (!EFI_ERROR(s)) {
        msg(L"Loading UFS boot manager\r\n");
        boot_path.root = paths[1].root;
        boot_path.lun = paths[1].lun;
        boot_path.file = (EFI_DEVICE_PATH_PROTOCOL){MEDIA_DEVICE_PATH,MEDIA_FILEPATH_DP,
                              {4+sizeof(boot_path.name),0}};
        memcpy(boot_path.name,L"\\EFI\\BOOT\\BOOTAA64.EFI",sizeof(boot_path.name));
        boot_path.end = paths[1].end;
        EFI_HANDLE boot;
        s = bs->LoadImage(FALSE,image,&boot_path.root.Header,NULL,0,&boot);
        if (!EFI_ERROR(s)) {
            msg(L"Starting boot manager from HD(1)\r\n");
            s = bs->StartImage(boot,NULL,NULL);
        }
    }
    msg(L"Stopped, EFI status\r\n"); hex(s);
    // Remain resident while the firmware owns the published callbacks.
    for (;;) bs->Stall(100000);
}
