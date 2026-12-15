// SPDX-License-Identifier: GPL-2.0-only
// 36 bits: root[6], middle[9], leaf[9], byte[12]. Level zero is leaf.
#define VA_LIMIT (1ULL << 36)
#define HOST_PAGES (K60_APERTURE_BYTES >> 12)

static K60_PROCESS *processOf(WDDM_ADAPTER *a,HANDLE h)
{
    for (K60_PROCESS *p=a->processes;p;p=p->next)
        if (p==h) return p;
    return NULL;
}

static NTSTATUS APIENTRY createProcess(HANDLE h,DXGKARG_CREATEPROCESS *q)
{
    WDDM_ADAPTER *a=h;
    if (!q || !q->hDxgkProcess) return STATUS_INVALID_PARAMETER;
    q->hKmdProcess=NULL;
    RUN(a);
    for (K60_PROCESS *p=a->processes;p;p=p->next)
        if (p->runtime==q->hDxgkProcess) return leave(a,STATUS_OBJECT_NAME_COLLISION);
    K60_PROCESS *p=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*p),K60_WDDM_TAG);
    if (!p) return leave(a,STATUS_INSUFFICIENT_RESOURCES);
    p->runtime=q->hDxgkProcess;
    p->next=a->processes;
    a->processes=p;
    q->hKmdProcess=p;
    return leave(a,0);
}

static NTSTATUS APIENTRY destroyProcess(HANDLE h,HANDLE proc)
{
    WDDM_ADAPTER *a=h;
    RUN(a);
    K60_PROCESS **link=&a->processes;
    while (*link && *link!=proc) link=&(*link)->next;
    K60_PROCESS *p=*link;
    if (!p) return leave(a,STATUS_INVALID_PARAMETER);
    if (p->devices) return leave(a,STATUS_DEVICE_BUSY);
    *link=p->next;
    ExFreePoolWithTag(p,K60_WDDM_TAG);
    return leave(a,0);
}

static SIZE_T APIENTRY rootSize(HANDLE h,DXGKARG_GETROOTPAGETABLESIZE *q)
{
    if (!h || !q || q->PhysicalAdapterIndex || q->NumberOfPte>64) return 0;
    q->NumberOfPte=64;
    return 4096;
}

static BOOLEAN tableAddress(D3DGPU_PHYSICAL_ADDRESS pa)
{
    return !pa.SegmentId && pa.SegmentOffset && !(pa.SegmentOffset&4095) &&
           pa.SegmentOffset<VA_LIMIT;
}

static VOID APIENTRY setRoot(HANDLE h,const DXGKARG_SETROOTPAGETABLE *q)
{
    WDDM_ADAPTER *a=h;
    if (!q || enter(a)) return;
    for (K60_CONTEXT *c=a->contexts;c;c=c->next) {
        if (c!=q->hContext || !c->device->process) continue;
        K60_PROCESS *p=c->device->process;
        if (!q->NumEntries) p->root=0;
        else if (q->NumEntries==64 && tableAddress(q->Address))
            p->root=q->Address.SegmentOffset;
        break;
    }
    leave(a,0);
}

// Sparse CPU host aperture shadow. Validate a complete batch before publishing.
static NTSTATUS hostPages(WDDM_ADAPTER *a,UINT segment,UINT index,UINT64 n,
                          const UINT32 *slots,const UINT64 *pages)
{
    if (segment!=K60_SEG_APERTURE || index || !n || n>HOST_PAGES || !slots)
        return STATUS_INVALID_PARAMETER;
    RUN(a);
    UINT32 *map=a->host;
    if (!map && !pages) return leave(a,STATUS_INVALID_PARAMETER);
    if (!map) map=ExAllocatePool2(POOL_FLAG_NON_PAGED,HOST_PAGES*sizeof(*map),K60_WDDM_TAG);
    if (!map) return leave(a,STATUS_INSUFFICIENT_RESOURCES);
    UINT i=0;
    for (;i<n;i++) {
        UINT s=slots[i];
        if (s>=HOST_PAGES || (map[s]&0x80000000u) ||
            (pages ? (map[s]!=0 || pages[i]>=HOST_PAGES) : !map[s])) break;
        map[s]|=0x80000000u;
    }
    if (i!=n) {
        while (i) map[slots[--i]]&=0x7fffffffu;
        if (!a->host) ExFreePoolWithTag(map,K60_WDDM_TAG);
        return leave(a,STATUS_INVALID_PARAMETER);
    }
    for (i=0;i<n;i++) map[slots[i]]=pages?(UINT)pages[i]+1:0;
    a->hostCount=pages?a->hostCount+(UINT)n:a->hostCount-(UINT)n;
    a->host=a->hostCount?map:NULL;
    if (!a->host) ExFreePoolWithTag(map,K60_WDDM_TAG);
    return leave(a,0);
}

static NTSTATUS APIENTRY mapHost(HANDLE h,const DXGKARG_MAPCPUHOSTAPERTURE *q)
{
    if (!q || !q->pMemorySegmentPages) return STATUS_INVALID_PARAMETER;
    return hostPages(h,q->SegmentId,q->PhysicalAdapterIndex,q->NumberOfPages,
                     q->pCpuHostAperturePages,q->pMemorySegmentPages);
}
static NTSTATUS APIENTRY unmapHost(HANDLE h,const DXGKARG_UNMAPCPUHOSTAPERTURE *q)
{
    if (!q) return STATUS_INVALID_PARAMETER;
    return hostPages(h,q->SegmentId,q->PhysicalAdapterIndex,q->NumberOfPages,
                     q->pCpuHostAperturePages,NULL);
}

static NTSTATUS queryVa(const DXGKARG_QUERYADAPTERINFO *q)
{
    if (q->Type==DXGKQAITYPE_UMDRIVERPRIVATE) {
        const UINT32 info[]={K60_WDDM_TAG,DXGKDDI_INTERFACE_VERSION_WDDM2_0,36,4096,3};
        if (q->OutputDataSize<sizeof(info)) return STATUS_BUFFER_TOO_SMALL;
        RtlCopyMemory(q->pOutputData,info,sizeof(info));
        return 0;
    }
    if (!q->pInputData || q->InputDataSize<sizeof(UINT)) return STATUS_INVALID_PARAMETER;
    if (q->Type==DXGKQAITYPE_GPUMMUCAPS) {
        const DXGK_QUERYGPUMMUCAPSIN *in=q->pInputData;
        DXGK_GPUMMUCAPS *c=q->pOutputData;
        if (in->PhysicalAdapterIndex) return STATUS_INVALID_PARAMETER;
        if (q->OutputDataSize<sizeof(*c)) return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(c,sizeof(*c));
        c->VirtualAddressBitCount=36;
        c->PageTableLevelCount=3;
        c->PageTableUpdateMode=DXGK_PAGETABLEUPDATE_GPU_PHYSICAL;
        c->ReadOnlyMemorySupported=c->NoExecuteMemorySupported=1;
        c->PageTableUpdateRequireAddressSpaceIdle=1;
        return 0;
    }
    const DXGK_QUERYPAGETABLELEVELDESCIN *in=q->pInputData;
    DXGK_PAGE_TABLE_LEVEL_DESC *d=q->pOutputData;
    if (in->PhysicalAdapterIndex || in->LevelIndex>2) return STATUS_INVALID_PARAMETER;
    if (q->OutputDataSize<sizeof(*d)) return STATUS_BUFFER_TOO_SMALL;
    *d=(DXGK_PAGE_TABLE_LEVEL_DESC){in->LevelIndex==2?6:9,0,0,4096,4096};
    return 0;
}

static UINT pm4(UINT opcode,UINT n)
{
    return 0x70000000u | (opcode<<16) | n |
        ((1u^__builtin_parity(opcode))<<23) | ((1u^__builtin_parity(n))<<15);
}

// Private paging stream. CP_MEM_WRITE target requires a privileged identity
// mapping. The SMMU operations are context-bank offsets, never CP registers.
// Offline encoder only. Do not submit this envelope directly to a ring.
static NTSTATUS encodeVa(WDDM_ADAPTER *a,DXGKARG_BUILDPAGINGBUFFER *p)
{
    K60_CMD_HEADER cmd={K60_CMD_MAGIC,0,0,0,0,0};
    UINT32 *body=(UINT32 *)((UINT8 *)p->pDmaBuffer+sizeof(cmd));
    UINT bytes=sizeof(cmd);
    RUN(a);
    if (p->Operation==DXGK_OPERATION_UPDATE_PAGE_TABLE) {
        const DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE *q=&p->UpdatePageTable;
        UINT n=q->NumPageTableEntries,level=q->PageTableLevel;
        UINT capacity=level==2?64:512;
        if (!processOf(a,q->hProcess) || level>2 || !n || n>capacity ||
            q->StartIndex>capacity-n || !q->pPageTableEntries || q->Flags.Use64KBPages ||
            q->UpdateMode!=DXGK_PAGETABLEUPDATE_GPU_PHYSICAL ||
            !tableAddress(q->PageTableAddress.GpuPhysical)) return leave(a,STATUS_INVALID_PARAMETER);
        bytes+=16+8*n;
        if (p->DmaSize<bytes) return leave(a,STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
        cmd.opcode=7; cmd.arg0=level; cmd.arg1=n;
        cmd.addr0=q->PageTableAddress.GpuPhysical.SegmentOffset+8ULL*q->StartIndex;
        for (UINT i=0;i<n;i++) {
            DXGK_PTE e=q->pPageTableEntries[q->Flags.Repeat?0:i];
            if (e.Valid && ((e.Flags&~0x19ULL) || e.PageAddress>=(VA_LIMIT>>12)))
                return leave(a,STATUS_INVALID_PARAMETER);
        }
        body[0]=pm4(0x3d,2+2*n);
        body[1]=(UINT)cmd.addr0;
        body[2]=(UINT)(cmd.addr0>>32);
        for (UINT i=0;i<n;i++) {
            DXGK_PTE e=q->pPageTableEntries[q->Flags.Repeat?0:i];
            UINT64 entry=(e.PageAddress<<12)|3;
            if (!level) entry|=0xf40ULL | (e.ReadOnly?128:0) | (e.NoExecute?(3ULL<<53):0);
            if (!e.Valid) entry=0;
            body[3+2*i]=(UINT)entry;
            body[4+2*i]=(UINT)(entry>>32);
        }
        body[3+2*n]=pm4(0x26,0);
    } else {
        const DXGK_BUILDPAGINGBUFFER_FLUSHTLB *q=&p->FlushTlb;
        K60_PROCESS *proc=processOf(a,q->hProcess);
        if (!proc || !proc->root || !tableAddress(q->RootPageTableAddress) ||
            proc->root!=q->RootPageTableAddress.SegmentOffset ||
            q->StartVirtualAddress>q->EndVirtualAddress || q->EndVirtualAddress>=VA_LIMIT)
            return leave(a,STATUS_INVALID_PARAMETER);
        const UINT32 sync[]={0x618,0,0x7f0,MAXULONG,0x7f4,1};
        bytes+=sizeof(sync);
        if (p->DmaSize<bytes) return leave(a,STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
        cmd.opcode=8; cmd.arg0=3; cmd.addr0=proc->root;
        RtlCopyMemory(body,sync,sizeof(sync));
    }
    RtlCopyMemory(p->pDmaBuffer,&cmd,sizeof(cmd));
    p->pDmaBuffer=(UINT8 *)p->pDmaBuffer+bytes;
    p->DmaSize-=bytes;
    return leave(a,0);
}
