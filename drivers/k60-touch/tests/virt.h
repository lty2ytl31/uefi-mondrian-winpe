// SPDX-License-Identifier: BSD-2-Clause-Patent
// QEMU virt only. Its 32-bit PCI aperture covers the phone's APSS DRV2.
// Windows cannot assign that root bridge with a second exclusive consumer
// at 0x17a20000. Both emulated PCI BARs reside below 0x17000000. Narrow
// only the matching BOCHS DSDT in the ephemeral VM, leave both SSDTs intact.
#include <Guid/Acpi.h>
#include <IndustryStandard/Acpi65.h>

static int same_bytes(const VOID *p,const VOID *q,UINTN n)
{
    const UINT8 *a=p,*b=q;
    for (UINTN i=0;i<n;i++) if (a[i]!=b[i]) return 0;
    return 1;
}
static UINT8 table_sum(const VOID *p,UINTN n)
{
    const UINT8 *a=p;
    UINT8 sum=0;
    for (UINTN i=0;i<n;i++) sum+=a[i];
    return sum;
}
static int vm_table(EFI_ACPI_DESCRIPTION_HEADER *h,const char *sig,UINTN min)
{
    return h && same_bytes(h,sig,4) && h->Length>=min && h->Length<=65536 &&
           !table_sum(h,h->Length);
}
static int virt_aperture(EFI_SYSTEM_TABLE *st)
{
    static const UINT8 window[]={
        0x87,23,0,0,12,1, 0,0,0,0, 0,0,0,0x10, 255,255,254,0x3e,
        0,0,0,0, 0,0,255,0x2e
    };
    EFI_GUID id=EFI_ACPI_20_TABLE_GUID;
    EFI_ACPI_6_5_ROOT_SYSTEM_DESCRIPTION_POINTER *rs=NULL;
    for (UINTN j=0;j<st->NumberOfTableEntries;j++) {
        EFI_CONFIGURATION_TABLE *ct=&st->ConfigurationTable[j];
        if (same_bytes(&ct->VendorGuid,&id,sizeof(id))) rs=ct->VendorTable;
    }
    if (!rs || !same_bytes(rs,"RSD PTR ",8) || rs->Length!=sizeof(*rs) ||
        table_sum(rs,sizeof(*rs))) return 0;
    EFI_ACPI_DESCRIPTION_HEADER *xs=(VOID *)(UINTN)rs->XsdtAddress;
    if (!vm_table(xs,"XSDT",sizeof(*xs))) return 0;
    for (UINTN i=sizeof(*xs);i+8<=xs->Length;i+=8) {
        UINT64 addr=0;
        st->BootServices->CopyMem(&addr,(UINT8 *)xs+i,8);
        EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE *f=(VOID *)(UINTN)addr;
        if (!vm_table((VOID *)f,"FACP",OFFSET_OF(EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE,XDsdt)+8))
            continue;
        EFI_ACPI_DESCRIPTION_HEADER *ds=(VOID *)(UINTN)f->XDsdt;
        if (!vm_table(ds,"DSDT",sizeof(*ds)) ||
            !same_bytes((UINT8 *)ds+10,"BOCHS BXPC    ",14)) return 0;
        UINT8 *w=NULL;
        for (UINTN j=sizeof(*ds);j+sizeof(window)<=ds->Length;j++) {
            UINT8 *candidate=(UINT8 *)ds+j;
            if (!same_bytes(candidate,window,sizeof(window))) continue;
            if (w) return 0;
            w=candidate;
        }
        if (!w) return 0;
        w[16]=0xff;w[17]=0x16;   // maximum 0x16ffffff
        w[24]=0;w[25]=7;         // length 0x07000000
        ds->Checksum-=table_sum(ds,ds->Length);
        return !table_sum(ds,ds->Length);
    }
    return 0;
}
