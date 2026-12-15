// SPDX-License-Identifier: GPL-2.0-only
// WDDM QueryAdapterInfo, video memory segments, allocations, and paging buffers.

static void copyWide(WCHAR *dst, SIZE_T maxChars, const char *src)
{
    SIZE_T i = 0;
    for (; i + 1 < maxChars && src[i]; i++) dst[i] = (WCHAR)(UCHAR)src[i];
    dst[i] = 0;
}

static NTSTATUS fillSegments(WDDM_ADAPTER *a, DXGK_QUERYSEGMENTOUT3 *out)
{
    if (!out) return STATUS_INVALID_PARAMETER;
    out->PagingBufferSegmentId = K60_SEG_APERTURE;
    out->PagingBufferSize = K60_PAGING_BUF_SIZE;
    out->PagingBufferPrivateDataSize = sizeof(K60_CMD_HEADER);
    if (!out->pSegmentDescriptor) {
        out->NbSegment = K60_WDDM_SEGMENTS;
        return STATUS_SUCCESS;
    }
    if (out->NbSegment < K60_WDDM_SEGMENTS) return STATUS_BUFFER_TOO_SMALL;
    out->NbSegment = K60_WDDM_SEGMENTS;
    RtlZeroMemory(out->pSegmentDescriptor, K60_WDDM_SEGMENTS * sizeof(DXGK_SEGMENTDESCRIPTOR3));

    // Segment 1: Shared system memory aperture (SM8475 unified LPDDR5).
    DXGK_SEGMENTDESCRIPTOR3 *ap = &out->pSegmentDescriptor[0];
    ap->Flags.Aperture = 1;
    ap->Flags.CpuVisible = 1;
    ap->Flags.CacheCoherent = 1;
    ap->Flags.PopulatedFromSystemMemory = 1;
    ap->BaseAddress.QuadPart = 0;
    ap->CpuTranslatedAddress.QuadPart = 0;
    ap->Size = K60_APERTURE_BYTES;
    ap->CommitLimit = K60_APERTURE_BYTES;

    // Segment 2: Linear GOP framebuffer window for primary scanout.
    DXGK_SEGMENTDESCRIPTOR3 *gop = &out->pSegmentDescriptor[1];
    gop->Flags.CpuVisible = 1;
    gop->Flags.DirectFlip = 1;
    gop->BaseAddress.QuadPart = a->started ? a->post.info.PhysicAddress.QuadPart : (LONGLONG)K60_GOP_SEG_BASE;
    gop->CpuTranslatedAddress = gop->BaseAddress;
    gop->Size = K60_GOP_SEG_BYTES;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmQueryAdapterInfo(HANDLE h, IN_CONST_PDXGKARG_QUERYADAPTERINFO q)
{
    WDDM_ADAPTER *a = h;
    if (!a || !q || !q->pOutputData) return STATUS_INVALID_PARAMETER;

    switch ((UINT)q->Type) {
    case DXGKQAITYPE_UMDRIVERPRIVATE:
    case DXGKQAITYPE_GPUMMUCAPS:
    case DXGKQAITYPE_PAGETABLELEVELDESC:
        return queryVa(q);
    case DXGKQAITYPE_DRIVERCAPS: {
        if (q->OutputDataSize < sizeof(DXGK_DRIVERCAPS)) return STATUS_BUFFER_TOO_SMALL;
        DXGK_DRIVERCAPS *caps = q->pOutputData;
        RtlZeroMemory(caps, sizeof(*caps));
        caps->HighestAcceptableAddress.QuadPart = 0xFFFFFFFFFULL; // 36-bit SM8475 SMMU
        caps->MaxAllocationListSlotId = K60_ALLOC_LIST_MAX;
        caps->ApertureSegmentCommitLimit = K60_APERTURE_BYTES;
        caps->MaxPointerWidth = 64;
        caps->MaxPointerHeight = 64;
        caps->PointerCaps.Color = 1;
        caps->SchedulingCaps.MultiEngineAware = 1;
        caps->MemoryManagementCaps.PagingNode = 1; // Copy node
        caps->PreemptionCaps.GraphicsPreemptionGranularity = D3DKMDT_GRAPHICS_PREEMPTION_DMA_BUFFER_BOUNDARY;
        caps->PreemptionCaps.ComputePreemptionGranularity = D3DKMDT_COMPUTE_PREEMPTION_DMA_BUFFER_BOUNDARY;
        caps->SupportNonVGA = TRUE;
        caps->SupportSmoothRotation = TRUE;
        caps->MemoryManagementCaps.VirtualAddressingSupported=1;
        caps->MemoryManagementCaps.GpuMmuSupported=1;
        caps->WDDMVersion = DXGKDDI_WDDMv2;
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_QUERYSEGMENT3: {
        if (q->OutputDataSize < sizeof(DXGK_QUERYSEGMENTOUT3)) return STATUS_BUFFER_TOO_SMALL;
        return fillSegments(a, (DXGK_QUERYSEGMENTOUT3 *)q->pOutputData);
    }
    case 27: { // Later GPUVERSION wire format, absent in the 2.0 header.
        typedef struct { WCHAR BiosVersion[32], GpuArchitecture[32]; } K60_VERSION;
        if (q->OutputDataSize < sizeof(K60_VERSION)) return STATUS_BUFFER_TOO_SMALL;
        K60_VERSION *ver = q->pOutputData;
        RtlZeroMemory(ver, sizeof(*ver));
        copyWide(ver->BiosVersion, RTL_NUMBER_OF(ver->BiosVersion), "SM8475 UEFI GOP");
        copyWide(ver->GpuArchitecture, RTL_NUMBER_OF(ver->GpuArchitecture), "Qualcomm Adreno 730");
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION: {
        if (q->OutputDataSize < sizeof(DXGK_DISPLAY_DRIVERCAPS_EXTENSION)) return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(q->pOutputData, sizeof(DXGK_DISPLAY_DRIVERCAPS_EXTENSION));
        return STATUS_SUCCESS;
    }
    default:
        return STATUS_NOT_SUPPORTED;
    }
}

static BOOLEAN validFormat(D3DDDIFORMAT fmt)
{
    return fmt == D3DDDIFMT_A8R8G8B8 || fmt == D3DDDIFMT_X8R8G8B8;
}

static NTSTATUS APIENTRY wddmGetStandardAlloc(HANDLE h, INOUT_PDXGKARG_GETSTANDARDALLOCATIONDRIVERDATA p)
{
    WDDM_ADAPTER *a = h;
    if (!a || !p) return STATUS_INVALID_PARAMETER;
    K60_ALLOC_DESC desc = {0};
    desc.magic = K60_ALLOC_MAGIC;
    desc.kind = (UINT32)p->StandardAllocationType;

    switch (p->StandardAllocationType) {
    case D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE: {
        const D3DKMDT_SHAREDPRIMARYSURFACEDATA *s = p->pCreateSharedPrimarySurfaceData;
        if (!s || !s->Width || !s->Height || s->Width > 8192 || s->Height > 8192 ||
            !validFormat(s->Format) || s->VidPnSourceId != 0)
            return STATUS_INVALID_PARAMETER;
        desc.width = s->Width;
        desc.height = s->Height;
        desc.pitch = s->Width * 4u;
        desc.format = s->Format;
        desc.primary = 1;
        break;
    }
    case D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE: {
        D3DKMDT_SHADOWSURFACEDATA *s = p->pCreateShadowSurfaceData;
        if (!s || !s->Width || !s->Height || s->Width > 8192 || s->Height > 8192 || !validFormat(s->Format))
            return STATUS_INVALID_PARAMETER;
        desc.width = s->Width;
        desc.height = s->Height;
        desc.pitch = s->Width * 4u;
        desc.format = s->Format;
        s->Pitch = desc.pitch;
        break;
    }
    case D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE: {
        D3DKMDT_STAGINGSURFACEDATA *s = p->pCreateStagingSurfaceData;
        if (!s || !s->Width || !s->Height || s->Width > 8192 || s->Height > 8192)
            return STATUS_INVALID_PARAMETER;
        desc.width = s->Width;
        desc.height = s->Height;
        desc.pitch = s->Width * 4u;
        desc.format = D3DDDIFMT_A8R8G8B8;
        s->Pitch = desc.pitch;
        break;
    }
    case D3DKMDT_STANDARDALLOCATION_GDISURFACE: {
        D3DKMDT_GDISURFACEDATA *s = p->pCreateGdiSurfaceData;
        if (!s || !s->Width || !s->Height || s->Width > 8192 || s->Height > 8192)
            return STATUS_INVALID_PARAMETER;
        desc.width = s->Width;
        desc.height = s->Height;
        desc.pitch = s->Width * 4u;
        desc.format = D3DDDIFMT_A8R8G8B8;
        s->Pitch = desc.pitch;
        break;
    }
    default:
        return STATUS_NOT_SUPPORTED;
    }

    p->AllocationPrivateDriverDataSize = sizeof(K60_ALLOC_DESC);
    p->ResourcePrivateDriverDataSize = 0;
    if (p->pAllocationPrivateDriverData) {
        RtlCopyMemory(p->pAllocationPrivateDriverData, &desc, sizeof(desc));
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmCreateAllocation(HANDLE h, INOUT_PDXGKARG_CREATEALLOCATION p)
{
    WDDM_ADAPTER *a = h;
    if (!p || !p->NumAllocations || !p->pAllocationInfo) return STATUS_INVALID_PARAMETER;
    RUN(a);
    K60_RESOURCE *res = NULL;
    if (p->Flags.Resource) {
        res = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*res), K60_WDDM_TAG);
        if (!res) return leave(a, STATUS_INSUFFICIENT_RESOURCES);
        res->magic = K60_ALLOC_MAGIC;
    }
    UINT created = 0;
    NTSTATUS st = STATUS_SUCCESS;
    for (; created < p->NumAllocations; created++) {
        DXGK_ALLOCATIONINFO *info = &p->pAllocationInfo[created];
        K60_ALLOC_DESC desc = {0};
        if (info->pPrivateDriverData && info->PrivateDriverDataSize == sizeof(K60_ALLOC_DESC)) {
            RtlCopyMemory(&desc, info->pPrivateDriverData, sizeof(desc));
            if (desc.magic != K60_ALLOC_MAGIC || !desc.width || !desc.height ||
                desc.width > 8192 || desc.height > 8192 || desc.pitch < desc.width * 4u) {
                st = STATUS_INVALID_PARAMETER;
                break;
            }
        } else {
            desc.magic = K60_ALLOC_MAGIC;
            desc.width = W;
            desc.height = H;
            desc.pitch = W * 4u;
            desc.format = a->post.info.ColorFormat;
        }
        SIZE_T bytes = ((SIZE_T)desc.pitch * desc.height + 4095u) & ~(SIZE_T)4095u;
        if (!bytes || bytes > K60_APERTURE_BYTES) {
            st = STATUS_INVALID_PARAMETER;
            break;
        }
        K60_ALLOC *al = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*al), K60_WDDM_TAG);
        if (!al) {
            st = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        al->magic = K60_ALLOC_MAGIC;
        al->desc = desc;
        al->size = bytes;
        al->segmentId = desc.primary ? K60_SEG_GOP : K60_SEG_APERTURE;
        al->physAddr = desc.primary ? a->post.info.PhysicAddress : (PHYSICAL_ADDRESS){0};

        info->hAllocation = al;
        info->Alignment = 4096;
        info->Size = bytes;
        info->PitchAlignedSize = bytes;
        info->HintedBank.Value = 0;
        info->PreferredSegment.Value = 0;
        info->PreferredSegment.SegmentId0 = al->segmentId;
        info->SupportedReadSegmentSet = (1u << (K60_SEG_APERTURE - 1)) | (desc.primary ? (1u << (K60_SEG_GOP - 1)) : 0);
        info->SupportedWriteSegmentSet = info->SupportedReadSegmentSet;
        info->EvictionSegmentSet = (1u << (K60_SEG_APERTURE - 1));
        info->AllocationPriority = desc.primary ? D3DDDI_ALLOCATIONPRIORITY_MAXIMUM : D3DDDI_ALLOCATIONPRIORITY_NORMAL;
        info->Flags.Value = 0;
        info->Flags.CpuVisible = 1;
        info->Flags.Cached = desc.primary ? 0 : 1;
        a->activeAllocations++;
    }
    if (st) {
        for (UINT j = 0; j < created; j++) {
            ExFreePoolWithTag(p->pAllocationInfo[j].hAllocation, K60_WDDM_TAG);
            p->pAllocationInfo[j].hAllocation = NULL;
            a->activeAllocations--;
        }
        if (res) ExFreePoolWithTag(res, K60_WDDM_TAG);
        return leave(a, st);
    }
    if (res) {
        res->allocCount = created;
        p->hResource = res;
        a->activeResources++;
    }
    return leave(a, STATUS_SUCCESS);
}

static NTSTATUS APIENTRY wddmDestroyAllocation(HANDLE h, IN_CONST_PDXGKARG_DESTROYALLOCATION p)
{
    WDDM_ADAPTER *a = h;
    if (!p) return STATUS_INVALID_PARAMETER;
    RUN(a);
    for (UINT i = 0; i < p->NumAllocations; i++) {
        K60_ALLOC *al = p->pAllocationList ? p->pAllocationList[i] : NULL;
        if (!al || al->magic != K60_ALLOC_MAGIC) return leave(a, STATUS_INVALID_PARAMETER);
        if (a->scanoutAlloc == al) a->scanoutAlloc = NULL;
        al->magic = 0;
        ExFreePoolWithTag(al, K60_WDDM_TAG);
        if (a->activeAllocations) a->activeAllocations--;
    }
    if (p->Flags.DestroyResource && p->hResource) {
        K60_RESOURCE *res = p->hResource;
        if (res->magic != K60_ALLOC_MAGIC) return leave(a, STATUS_INVALID_PARAMETER);
        res->magic = 0;
        ExFreePoolWithTag(res, K60_WDDM_TAG);
        if (a->activeResources) a->activeResources--;
    }
    return leave(a, STATUS_SUCCESS);
}

static NTSTATUS APIENTRY wddmDescribeAllocation(HANDLE h, INOUT_PDXGKARG_DESCRIBEALLOCATION p)
{
    WDDM_ADAPTER *a = h;
    if (!a || !p || !p->hAllocation) return STATUS_INVALID_PARAMETER;
    const K60_ALLOC *al = p->hAllocation;
    if (al->magic != K60_ALLOC_MAGIC) return STATUS_INVALID_PARAMETER;
    p->Width = al->desc.width;
    p->Height = al->desc.height;
    p->Format = al->desc.format;
    p->MultisampleMethod.NumSamples = 1;
    p->MultisampleMethod.NumQualityLevels = 0;
    p->RefreshRate.Numerator = 60;
    p->RefreshRate.Denominator = 1;
    p->PrivateDriverFormatAttribute = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmOpenAllocation(HANDLE h, IN_CONST_PDXGKARG_OPENALLOCATION p)
{
    K60_DEVICE *dev = h;
    if (!dev || !p || !p->NumAllocations || !p->pOpenAllocation) return STATUS_INVALID_PARAMETER;
    UINT opened = 0;
    for (; opened < p->NumAllocations; opened++) {
        if (!p->pOpenAllocation[opened].hAllocation) break;
        K60_OPEN_ALLOC *oa = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*oa), K60_WDDM_TAG);
        if (!oa) break;
        oa->magic = K60_ALLOC_MAGIC;
        oa->kmtHandle = p->pOpenAllocation[opened].hAllocation;
        oa->device = dev;
        p->pOpenAllocation[opened].hDeviceSpecificAllocation = oa;
        dev->openAllocCount++;
    }
    if (opened < p->NumAllocations) {
        for (UINT j = 0; j < opened; j++) {
            ExFreePoolWithTag(p->pOpenAllocation[j].hDeviceSpecificAllocation, K60_WDDM_TAG);
            p->pOpenAllocation[j].hDeviceSpecificAllocation = NULL;
            if (dev->openAllocCount) dev->openAllocCount--;
        }
        return p->pOpenAllocation[opened].hAllocation ? STATUS_INSUFFICIENT_RESOURCES : STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmCloseAllocation(HANDLE h, IN_CONST_PDXGKARG_CLOSEALLOCATION p)
{
    K60_DEVICE *dev = h;
    if (!dev || !p || !p->pOpenHandleList) return STATUS_INVALID_PARAMETER;
    for (UINT i = 0; i < p->NumAllocations; i++) {
        K60_OPEN_ALLOC *oa = p->pOpenHandleList[i];
        if (!oa || oa->magic != K60_ALLOC_MAGIC || oa->device != dev) return STATUS_INVALID_PARAMETER;
        oa->magic = 0;
        ExFreePoolWithTag(oa, K60_WDDM_TAG);
        if (dev->openAllocCount) dev->openAllocCount--;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmBuildPagingBuffer(HANDLE h, IN_PDXGKARG_BUILDPAGINGBUFFER p)
{
    WDDM_ADAPTER *a = h;
    if (!a || !p) return STATUS_INVALID_PARAMETER;
    if (p->DmaSize < sizeof(K60_CMD_HEADER)) return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    if (!p->pDmaBuffer) return STATUS_INVALID_PARAMETER;
    if (p->Operation==DXGK_OPERATION_UPDATE_PAGE_TABLE || p->Operation==DXGK_OPERATION_FLUSH_TLB)
        return encodeVa(a,p);
    K60_CMD_HEADER *cmd = p->pDmaBuffer;
    RtlZeroMemory(cmd, sizeof(*cmd));
    cmd->magic = K60_CMD_MAGIC;
    switch (p->Operation) {
    case DXGK_OPERATION_MAP_APERTURE_SEGMENT:
        cmd->opcode = 1;
        cmd->arg0 = p->MapApertureSegment.SegmentId;
        cmd->arg1 = (UINT32)p->MapApertureSegment.NumberOfPages;
        cmd->addr0 = p->MapApertureSegment.OffsetInPages;
        break;
    case DXGK_OPERATION_UNMAP_APERTURE_SEGMENT:
        cmd->opcode = 2;
        cmd->arg0 = p->UnmapApertureSegment.SegmentId;
        cmd->arg1 = (UINT32)p->UnmapApertureSegment.NumberOfPages;
        cmd->addr0 = p->UnmapApertureSegment.OffsetInPages;
        break;
    case DXGK_OPERATION_TRANSFER:
        cmd->opcode = 3;
        cmd->arg0 = (UINT32)p->Transfer.TransferSize;
        cmd->addr0 = p->Transfer.Source.SegmentAddress.QuadPart;
        cmd->addr1 = p->Transfer.Destination.SegmentAddress.QuadPart;
        break;
    case DXGK_OPERATION_FILL:
        cmd->opcode = 4;
        cmd->arg0 = (UINT32)p->Fill.FillSize;
        cmd->arg1 = p->Fill.FillPattern;
        cmd->addr0 = p->Fill.Destination.SegmentAddress.QuadPart;
        break;
    default:
        return STATUS_NOT_SUPPORTED;
    }
    p->pDmaBuffer = (UINT8 *)p->pDmaBuffer + sizeof(K60_CMD_HEADER);
    p->DmaSize -= sizeof(K60_CMD_HEADER);
    return STATUS_SUCCESS;
}
