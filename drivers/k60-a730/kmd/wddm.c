// SPDX-License-Identifier: MIT
// Linkable portions of the K60 WDDM miniport. No DriverEntry until there
// is a protected submission path, GPU reset, and a working memory manager.
#include "wddm.h"
#include <bcrypt.h>
#include "digests.inc"

NTSTATUS A730AdapterCaps(const struct a730_state *backend, const struct k60_caps *caps,
                         const DXGKARG_QUERYADAPTERINFO *query)
{
    if (!query || query->Type != DXGKQAITYPE_UMDRIVERPRIVATE)
        return STATUS_NOT_SUPPORTED;
    if (!query->pOutputData || query->OutputDataSize != sizeof(*caps))
        return STATUS_INVALID_PARAMETER;
    if (!backend || !backend->ready || backend->missing || backend->msm_minor < 6 ||
        !caps || !caps->api || (caps->api & ~(K60_CAP_D3D11 | K60_CAP_D3D12)) ||
        !k60_has_caps(caps, caps->api) || caps->gmem != backend->gmem ||
        (backend->chip != caps->chip && backend->chip != (0xffff00000000ULL | caps->chip)))
        return STATUS_DEVICE_NOT_READY;
    RtlCopyMemory(query->pOutputData, caps, sizeof(*caps));
    return STATUS_SUCCESS;
}

NTSTATUS A730Resources(const DXGKRNL_INTERFACE *dx, uint32_t *missing)
{
    if (!missing) return STATUS_INVALID_PARAMETER;
    *missing = A730_REQUIRED;
    if (!dx || !dx->DxgkCbGetDeviceInformation) return STATUS_INVALID_PARAMETER;
    DXGK_DEVICE_INFO info = {0};
    NTSTATUS result = dx->DxgkCbGetDeviceInformation(dx->DeviceHandle, &info);
    if (!NT_SUCCESS(result)) return result;
    const CM_RESOURCE_LIST *list = info.TranslatedResourceList;
    if (!list || list->Count != 1) return STATUS_DEVICE_CONFIGURATION_ERROR;

    const CM_PARTIAL_RESOURCE_LIST *parts = &list->List[0].PartialResourceList;
    struct a730_span mem[32];
    ULONG n = 0, irqs = 0;
    if (parts->Count > 64) return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (ULONG i = 0; i < parts->Count; i++) {
        const CM_PARTIAL_RESOURCE_DESCRIPTOR *r = &parts->PartialDescriptors[i];
        if (r->Type == CmResourceTypeMemory) {
            if (n >= RTL_NUMBER_OF(mem) || r->u.Memory.Start.QuadPart < 0 ||
                (r->Flags & (CM_RESOURCE_MEMORY_READ_ONLY | CM_RESOURCE_MEMORY_WRITE_ONLY)))
                return STATUS_DEVICE_CONFIGURATION_ERROR;
            mem[n].start = (uint64_t)r->u.Memory.Start.QuadPart;
            mem[n++].size = r->u.Memory.Length;
        } else if (r->Type == CmResourceTypeInterrupt) {
            // Translated vectors are not raw GIC numbers. Only count level interrupts.
            if (!(r->Flags & (CM_RESOURCE_INTERRUPT_LATCHED | CM_RESOURCE_INTERRUPT_MESSAGE)))
                irqs++;
        } else if (r->Type == CmResourceTypeDeviceSpecific && i + 1 != parts->Count) {
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
    }
    *missing = a730_missing(mem, n, irqs);
    return *missing ? STATUS_DEVICE_CONFIGURATION_ERROR : STATUS_SUCCESS;
}

NTSTATUS A730Firmware(const struct a730_blob *pinned, struct a730_fw *fw)
{
    if (!fw) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(fw, sizeof(*fw));
    if (!pinned) return STATUS_INVALID_PARAMETER;
    // Kernel-owned read-only buffers must outlive fw. Verify the exact set
    // before constructing views. This does not replace PAS authentication.
    for (unsigned i = 0; i < IMAGE_COUNT; i++) {
        UCHAR digest[32];
        if (!pinned[i].p || !pinned[i].len || pinned[i].len > 1024 * 1024)
            return STATUS_INVALID_BUFFER_SIZE;
        NTSTATUS status = BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0,
            (PUCHAR)pinned[i].p, (ULONG)pinned[i].len, digest, sizeof(digest));
        if (!NT_SUCCESS(status)) return status;
        if (RtlCompareMemory(digest, digests[i], sizeof(digest)) != sizeof(digest))
            return STATUS_INVALID_IMAGE_HASH;
    }
    return a730_parse_fw(pinned, fw) ? STATUS_SUCCESS : STATUS_INVALID_IMAGE_FORMAT;
}

NTSTATUS A730Escape(const struct a730_state *backend, const DXGKARG_ESCAPE *args)
{
    if (!args || !args->hDevice) return STATUS_INVALID_PARAMETER;
    switch (a730_query(backend, args->pPrivateDriverData, args->PrivateDriverDataSize)) {
    case A730_OK: return STATUS_SUCCESS;
    case A730_OTHER: return STATUS_NOT_SUPPORTED;
    case A730_OFFLINE: return STATUS_DEVICE_NOT_READY;
    default: return STATUS_INVALID_PARAMETER;
    }
}
