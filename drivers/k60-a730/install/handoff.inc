// SPDX-License-Identifier: GPL-2.0-only
// K9GP is a new firmware contract, not a table present on V7. No INF,
// registry, user command or fallback constant can opt the machine in.
__declspec(noinline) int K60LeaseTable(const uint8_t *t,struct k60_limit *limits,ULONG *ticket)
{
    unsigned checksum=0;
    for (unsigned i=0;i<64;i++) checksum+=t[i];
    if ((checksum&255) || rd32(t)!=0x5047394b || rd32(t+4)!=64 || t[8]!=1 ||
        rd32(t+36)!=K60_MODEL || rd32(t+40)!=0x1ff ||
        !rd32(t+44) || rd32(t+44)==MAXULONG ||
        rd32(t+48)!=BOARD_ZAP_PA || rd32(t+52)!=BOARD_ZAP_LEN) return 0;
    for (unsigned i=0;i<2;i++) {
        ULONG index=rd32(t+56+4*i);
        if (!index || index>limits[i].ceiling) return 0;
    }
    for (unsigned i=0;i<2;i++)
        limits[i].floor=limits[i].ceiling=rd32(t+56+4*i);
    *ticket=rd32(t+44);
    return 1;
}
static NTSTATUS PrepareLocal(K60_BOARD_CTX *b,WDFDEVICE dev,WDFCMRESLIST raw,WDFCMRESLIST list)
{
    struct k60_native *n=&b->native;
    ULONG ids[256],size=0,count=0,ticket=0;
    uint8_t table[64];
    if (n->ticket || !NT_SUCCESS(ExEnumerateSystemFirmwareTables(0x41435049,ids,sizeof(ids),&size)) ||
        size>sizeof(ids) || size%4) return STATUS_DEVICE_NOT_READY;
    for (ULONG i=0;i<size/4;i++) count+=ids[i]==0x5047394b;
    if (count!=1 || !NT_SUCCESS(ExGetSystemFirmwareTable(0x41435049,0x5047394b,
        table,sizeof(table),&size)) || size!=64 || !K60LeaseTable(table,b->limits,&ticket) ||
        !MapRecovery(&b->cycle,raw,list)) return STATUS_DEVICE_CONFIGURATION_ERROR;
    n->core=b->cycle.core;
    n->gmu=b->cycle.gmu;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR ar[3]={0},tr[3]={0};
    for (ULONG i=0;i<12;i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR a=WdfCmResourceListGetDescriptor(raw,i);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r=WdfCmResourceListGetDescriptor(list,i);
        if (!a || !r) return STATUS_DEVICE_CONFIGURATION_ERROR;
        if (r->Type==CmResourceTypeInterrupt) {
            for (unsigned j=0;j<3;j++) if (lines[j]==a->u.Interrupt.Vector) {
                ar[j]=a; tr[j]=r; n->vectors[j]=r->u.Interrupt.Vector;
            }
            continue;
        }
        PHYSICAL_ADDRESS pa=r->u.Memory.Start;
        volatile ULONG **dest=NULL;
        ULONG len=4096;
        switch (pa.QuadPart) {
        case 0x3de9000: dest=&n->tbu[0]; break;
        case 0x3ded000: dest=&n->tbu[1]; break;
        case 0x3da0000: dest=&n->mmu; len=0x40000; break;
        case 0x3d50000: dest=&n->rscc; len=0x10000; break;
        default: continue;
        }
        if (*dest || a->u.Memory.Start.QuadPart!=pa.QuadPart ||
            a->u.Memory.Length!=len || r->u.Memory.Length!=len)
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        *dest=MmMapIoSpaceEx(pa,len,PAGE_READWRITE|PAGE_NOCACHE);
        if (!*dest) return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!n->rscc || !n->mmu || !n->tbu[0] || !n->tbu[1]) return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (unsigned i=0;i<3;i++) {
        if (!ar[i] || !tr[i] || !n->vectors[i]) return STATUS_DEVICE_CONFIGURATION_ERROR;
        for (unsigned j=0;j<i;j++) if (n->vectors[i]==n->vectors[j]) return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    // Interrupt enable masks GMU sources before the main D0 claim.
    if (!K60Reserve(n)) return STATUS_DEVICE_BUSY;
    for (unsigned i=0;i<3;i++) {
        WDF_INTERRUPT_CONFIG cfg;
        WDF_INTERRUPT_CONFIG_INIT(&cfg,native_isr,NULL);
        cfg.InterruptRaw=ar[i]; cfg.InterruptTranslated=tr[i];
        cfg.ShareVector=WdfFalse;
        cfg.EvtInterruptEnable=irq_enable;
        cfg.EvtInterruptDisable=irq_disable;
        WDF_OBJECT_ATTRIBUTES attr;
        WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr,K60_IRQ);
        NTSTATUS st=WdfInterruptCreate(dev,&cfg,&attr,&n->irq[i]);
        if (!NT_SUCCESS(st)) return st;
        struct k60_irq *line=GetK60Line(n->irq[i]);
        line->native=n; line->line=i;
    }
    n->ticket=ticket;
    b->cycle.bus.header.Context=n;
    b->cycle.bus.op=native_op;
    b->cycle.bus.scm=native_scm;
    return STATUS_SUCCESS;
}
