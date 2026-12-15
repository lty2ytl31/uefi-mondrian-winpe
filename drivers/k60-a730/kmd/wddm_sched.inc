// SPDX-License-Identifier: GPL-2.0-only
// WDDM device, context, DMA submission, preemption, fence, TDR, and scanout DDIs.

static NTSTATUS APIENTRY wddmCreateDevice(HANDLE h, INOUT_PDXGKARG_CREATEDEVICE p)
{
    WDDM_ADAPTER *a = h;
    if (!p) return STATUS_INVALID_PARAMETER;
    RUN(a);
    K60_PROCESS *proc=processOf(a,p->hKmdProcess);
    if (p->hKmdProcess && !proc) return leave(a,STATUS_INVALID_PARAMETER);
    K60_DEVICE *dev = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*dev), K60_WDDM_TAG);
    if (!dev) return leave(a, STATUS_INSUFFICIENT_RESOURCES);
    dev->process=proc;
    if (proc) proc->devices++;
    dev->adapter = a;
    dev->systemDevice = p->Flags.SystemDevice ? TRUE : FALSE;
    p->hDevice = dev;
    a->activeDevices++;
    return leave(a, STATUS_SUCCESS);
}

static NTSTATUS APIENTRY wddmDestroyDevice(HANDLE h)
{
    K60_DEVICE *dev = h;
    if (!dev || !dev->adapter) return STATUS_INVALID_PARAMETER;
    WDDM_ADAPTER *a = dev->adapter;
    LOCK(a);
    if (dev->contextCount || dev->openAllocCount) return leave(a, STATUS_DEVICE_BUSY);
    if (dev->process) dev->process->devices--;
    if (a->activeDevices) a->activeDevices--;
    ExFreePoolWithTag(dev, K60_WDDM_TAG);
    return leave(a, STATUS_SUCCESS);
}

static NTSTATUS APIENTRY wddmCreateContext(HANDLE h, INOUT_PDXGKARG_CREATECONTEXT p)
{
    K60_DEVICE *dev = h;
    if (!dev || !dev->adapter || !p) return STATUS_INVALID_PARAMETER;
    if (p->NodeOrdinal >= K60_WDDM_NODES) return STATUS_INVALID_PARAMETER;
    WDDM_ADAPTER *a = dev->adapter;
    RUN(a);
    K60_CONTEXT *ctx = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ctx), K60_WDDM_TAG);
    if (!ctx) return leave(a, STATUS_INSUFFICIENT_RESOURCES);
    ctx->device = dev;
    ctx->nodeOrdinal = p->NodeOrdinal;
    ctx->engineOrdinal = 0;
    ctx->next=a->contexts;
    a->contexts=ctx;
    ctx->systemContext = p->Flags.SystemContext ? TRUE : FALSE;
    p->hContext = ctx;
    p->ContextInfo.DmaBufferSize = K60_DMA_BUF_SIZE;
    p->ContextInfo.DmaBufferSegmentSet = (1u << (K60_SEG_APERTURE - 1));
    p->ContextInfo.DmaBufferPrivateDataSize = sizeof(K60_CMD_HEADER);
    p->ContextInfo.AllocationListSize = K60_ALLOC_LIST_MAX;
    p->ContextInfo.PatchLocationListSize = K60_PATCH_LIST_MAX;
    dev->contextCount++;
    a->activeContexts++;
    return leave(a, STATUS_SUCCESS);
}

static NTSTATUS APIENTRY wddmDestroyContext(HANDLE h)
{
    K60_CONTEXT *ctx = h;
    if (!ctx || !ctx->device || !ctx->device->adapter) return STATUS_INVALID_PARAMETER;
    K60_DEVICE *dev = ctx->device;
    WDDM_ADAPTER *a = dev->adapter;
    LOCK(a);
    K60_CONTEXT **link=&a->contexts;
    while (*link && *link!=ctx) link=&(*link)->next;
    if (!*link) return leave(a,STATUS_INVALID_PARAMETER);
    *link=ctx->next;
    if (dev->contextCount) dev->contextCount--;
    if (a->activeContexts) a->activeContexts--;
    ExFreePoolWithTag(ctx, K60_WDDM_TAG);
    return leave(a, STATUS_SUCCESS);
}

static NTSTATUS APIENTRY wddmRender(HANDLE h, INOUT_PDXGKARG_RENDER p)
{
    K60_CONTEXT *ctx = h;
    if (!ctx || !p || !p->pDmaBuffer) return STATUS_INVALID_PARAMETER;
    if (p->DmaSize < sizeof(K60_CMD_HEADER)) return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    K60_CMD_HEADER *cmd = p->pDmaBuffer;
    RtlZeroMemory(cmd, sizeof(*cmd));
    cmd->magic = K60_CMD_MAGIC;
    cmd->opcode = 5;
    cmd->arg0 = p->CommandLength;
    cmd->arg1 = ctx->nodeOrdinal;
    p->pDmaBuffer = (UINT8 *)p->pDmaBuffer + sizeof(K60_CMD_HEADER);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmPresent(HANDLE h, INOUT_PDXGKARG_PRESENT p)
{
    K60_CONTEXT *ctx = h;
    if (!ctx || !p || !p->pDmaBuffer) return STATUS_INVALID_PARAMETER;
    if (p->DmaSize < sizeof(K60_CMD_HEADER)) return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    K60_CMD_HEADER *cmd = p->pDmaBuffer;
    RtlZeroMemory(cmd, sizeof(*cmd));
    cmd->magic = K60_CMD_MAGIC;
    cmd->opcode = 6;
    cmd->arg0 = p->SubRectCnt;
    cmd->arg1 = p->Flags.Value;
    p->pDmaBuffer = (UINT8 *)p->pDmaBuffer + sizeof(K60_CMD_HEADER);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmPatch(HANDLE h, IN_CONST_PDXGKARG_PATCH p)
{
    WDDM_ADAPTER *a = h;
    if (!a || !p) return STATUS_INVALID_PARAMETER;
    if (p->DmaBufferSubmissionEndOffset < p->DmaBufferSubmissionStartOffset)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

// DIRQL-safe: lock-free per-node monotonic fence tracking + DxgkCbNotifyInterrupt.
static NTSTATUS APIENTRY wddmSubmitCommand(HANDLE h, IN_CONST_PDXGKARG_SUBMITCOMMAND p)
{
    WDDM_ADAPTER *a = h;
    if (!a || !p || p->NodeOrdinal >= K60_WDDM_NODES) return STATUS_INVALID_PARAMETER;
    if (!a->started || a->inReset) return STATUS_DEVICE_NOT_READY;
    UINT node = p->NodeOrdinal;
    InterlockedExchange((volatile LONG *)&a->submittedFence[node], (LONG)p->SubmissionFenceId);
    InterlockedExchange((volatile LONG *)&a->completedFence[node], (LONG)p->SubmissionFenceId);
    InterlockedExchange((volatile LONG *)&a->lastCompletedFence, (LONG)p->SubmissionFenceId);
    if (a->notifyInterrupt) {
        DXGKARGCB_NOTIFY_INTERRUPT_DATA ev = {0};
        ev.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
        ev.DmaCompleted.SubmissionFenceId = p->SubmissionFenceId;
        ev.DmaCompleted.NodeOrdinal = node;
        ev.DmaCompleted.EngineOrdinal = p->EngineOrdinal;
        a->notifyInterrupt(a->post.handle, &ev);
    }
    if (a->queueDpc) a->queueDpc(a->post.handle);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmPreemptCommand(HANDLE h, IN_CONST_PDXGKARG_PREEMPTCOMMAND p)
{
    WDDM_ADAPTER *a = h;
    if (!a || !p || p->NodeOrdinal >= K60_WDDM_NODES) return STATUS_INVALID_PARAMETER;
    if (!a->started) return STATUS_DEVICE_NOT_READY;
    UINT node = p->NodeOrdinal;
    UINT last = (UINT)a->completedFence[node];
    a->preemptedFence[node] = p->PreemptionFenceId;
    if (a->notifyInterrupt) {
        DXGKARGCB_NOTIFY_INTERRUPT_DATA ev = {0};
        ev.InterruptType = DXGK_INTERRUPT_DMA_PREEMPTED;
        ev.DmaPreempted.PreemptionFenceId = p->PreemptionFenceId;
        ev.DmaPreempted.LastCompletedFenceId = last;
        ev.DmaPreempted.NodeOrdinal = node;
        ev.DmaPreempted.EngineOrdinal = p->EngineOrdinal;
        a->notifyInterrupt(a->post.handle, &ev);
    }
    if (a->queueDpc) a->queueDpc(a->post.handle);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmQueryCurrentFence(HANDLE h, INOUT_PDXGKARG_QUERYCURRENTFENCE p)
{
    WDDM_ADAPTER *a = h;
    if (!a || !p) return STATUS_INVALID_PARAMETER;
    p->CurrentFence = (UINT)a->lastCompletedFence;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmResetFromTimeout(HANDLE h)
{
    WDDM_ADAPTER *a = h;
    if (!a) return STATUS_INVALID_PARAMETER;
    a->inReset = TRUE;
    a->resetCount++;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmRestartFromTimeout(HANDLE h)
{
    WDDM_ADAPTER *a = h;
    if (!a) return STATUS_INVALID_PARAMETER;
    a->inReset = FALSE;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmCollectDbgInfo(HANDLE h, IN_CONST_PDXGKARG_COLLECTDBGINFO p)
{
    WDDM_ADAPTER *a = h;
    if (!a || !p) return STATUS_INVALID_PARAMETER;
    if (p->pBuffer && p->BufferSize >= 16) {
        UINT32 *out = p->pBuffer;
        out[0] = K60_WDDM_TAG;
        out[1] = a->resetCount;
        out[2] = (UINT32)a->completedFence[0];
        out[3] = (UINT32)a->completedFence[1];
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmEscape(HANDLE h, IN_CONST_PDXGKARG_ESCAPE p)
{
    WDDM_ADAPTER *a = h;
    if (!a || !p || !p->hDevice) return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED;
}

// Formal WDDM primary scanout address flip (DIRQL-safe, lock-free).
static NTSTATUS APIENTRY wddmSetVidPnSourceAddress(HANDLE h, IN_CONST_PDXGKARG_SETVIDPNSOURCEADDRESS p)
{
    WDDM_ADAPTER *a = h;
    if (!a || !p || p->VidPnSourceId != 0) return STATUS_INVALID_PARAMETER;
    if (!a->started || !a->active) return STATUS_DEVICE_NOT_READY;
    if (p->hAllocation) {
        const K60_ALLOC *al = p->hAllocation;
        if (al->magic != K60_ALLOC_MAGIC || !al->desc.primary) return STATUS_INVALID_PARAMETER;
        if (p->PrimarySegment != K60_SEG_GOP && p->PrimarySegment != K60_SEG_APERTURE)
            return STATUS_NOT_SUPPORTED;
        a->scanoutAlloc = al;
        a->scanoutSegment = p->PrimarySegment;
        a->scanoutAddress = p->PrimaryAddress;
        return STATUS_SUCCESS;
    }
    if (p->PrimarySegment != 0 || p->PrimaryAddress.QuadPart != a->post.info.PhysicAddress.QuadPart)
        return STATUS_NOT_SUPPORTED;
    a->scanoutAlloc = NULL;
    a->scanoutSegment = 0;
    a->scanoutAddress = p->PrimaryAddress;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY wddmControlInterrupt(HANDLE h, IN_CONST_DXGK_INTERRUPT_TYPE type, IN_BOOLEAN enable)
{
    WDDM_ADAPTER *a = h;
    if (!a) return STATUS_INVALID_PARAMETER;
    if (type == DXGK_INTERRUPT_CRTC_VSYNC) {
        a->vsyncEnabled = enable;
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY wddmGetScanLine(HANDLE h, INOUT_PDXGKARG_GETSCANLINE p)
{
    WDDM_ADAPTER *a = h;
    if (!a || !p || p->VidPnTargetId != a->target) return STATUS_INVALID_PARAMETER;
    p->InVerticalBlank = TRUE;
    p->ScanLine = 0;
    return STATUS_SUCCESS;
}

static BOOLEAN APIENTRY wddmInterrupt(IN_CONST_PVOID h, IN_ULONG msg)
{
    (void)h; (void)msg;
    return FALSE;
}

static VOID APIENTRY wddmDpc(IN_CONST_PVOID h)
{
    WDDM_ADAPTER *a = h;
    if (a && a->notifyDpc) a->notifyDpc(a->post.handle);
}

static NTSTATUS APIENTRY wddmSetPalette(HANDLE h, IN_CONST_PDXGKARG_SETPALETTE p)
{
    (void)h; (void)p;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY wddmSetPointerPosition(HANDLE h, IN_CONST_PDXGKARG_SETPOINTERPOSITION p)
{
    (void)h; (void)p;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY wddmSetPointerShape(HANDLE h, IN_CONST_PDXGKARG_SETPOINTERSHAPE p)
{
    (void)h; (void)p;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY wddmAcqSwizzle(HANDLE h, INOUT_PDXGKARG_ACQUIRESWIZZLINGRANGE p)
{
    (void)h; (void)p;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY wddmRelSwizzle(HANDLE h, IN_CONST_PDXGKARG_RELEASESWIZZLINGRANGE p)
{
    (void)h; (void)p;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY wddmRecommendTopology(HANDLE h, IN_CONST_PDXGKARG_RECOMMENDVIDPNTOPOLOGY_CONST p)
{
    (void)h; (void)p;
    return STATUS_GRAPHICS_NO_RECOMMENDED_VIDPN_TOPOLOGY;
}
