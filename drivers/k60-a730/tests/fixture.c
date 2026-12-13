// SPDX-License-Identifier: MIT
// Test-only WDK and D3DKMT fixtures. Linked only into the offline emulator.
#include "../kmd/wddm.h"
#include "../adapter.h"

static NTSTATUS APIENTRY device_info(HANDLE arg, PDXGK_DEVICE_INFO info)
{
    info->TranslatedResourceList = (PCM_RESOURCE_LIST)arg;
    return STATUS_SUCCESS;
}

__declspec(dllexport) unsigned fixture_resources(unsigned mode)
{
    union { CM_RESOURCE_LIST list; uint8_t buf[1024]; } storage = {0};
    DXGKRNL_INTERFACE dx = {0};
    dx.DeviceHandle = &storage.list;
    dx.DxgkCbGetDeviceInformation = device_info;
    storage.list.Count = 1;
    CM_PARTIAL_RESOURCE_LIST *parts = &storage.list.List[0].PartialResourceList;
    const uint32_t spans[][2] = {
        {0x03d00000, 0x40000}, {0x03d9e000, 0x1000}, {0x03d61000, 0x800},
        {0x03d6a000, 0x35000}, {0x03d50000, 0x10000}, {0x0b290000, 0x10000},
        {0x03da0000, 0x40000}
    };
    for (unsigned i = 0; i < (mode == 0 ? 3u : 7u); i++) {
        CM_PARTIAL_RESOURCE_DESCRIPTOR *r = &parts->PartialDescriptors[parts->Count++];
        r->Type = CmResourceTypeMemory;
        r->u.Memory.Start.QuadPart = spans[i][0];
        r->u.Memory.Length = spans[i][1];
    }
    for (unsigned i = 0; i < (mode == 0 ? 1u : 3u); i++) {
        CM_PARTIAL_RESOURCE_DESCRIPTOR *r = &parts->PartialDescriptors[parts->Count++];
        r->Type = CmResourceTypeInterrupt;
        r->u.Interrupt.Vector = 80 + i;
    }
    if (mode == 2) parts->PartialDescriptors[0].u.Memory.Length--;
    if (mode == 3) parts->PartialDescriptors[0].Flags = CM_RESOURCE_MEMORY_READ_ONLY;
    if (mode == 4) parts->PartialDescriptors[8].Flags = CM_RESOURCE_INTERRUPT_LATCHED;
    uint32_t missing = 0;
    NTSTATUS st = A730Resources(&dx, &missing);
    return NT_SUCCESS(st) == (missing == 0) ? missing : ~0u;
}

__declspec(dllexport) int fixture_firmware(const struct a730_blob *in, unsigned trusted)
{
    struct a730_fw out;
    if (trusted ? !NT_SUCCESS(A730Firmware(in, &out)) : !a730_parse_fw(in, &out))
        return !out.copies && !out.sqe.p ? 0 : -1;
    return out.sqe.len == 74672 && out.sqe.p == in[SQE].p + 4 &&
        out.zap.p == in[B01].p && out.zap.len == 2236 &&
        out.copy[0].bytes == 476 && out.copy[1].va == 0x4000 &&
        out.copy[1].bytes == 56492 && out.copy[2].bytes == 40 &&
        out.copy[3].bytes == 24 && out.allocations == 11 && out.copies == 4;
}

__declspec(dllexport) int fixture_id(const wchar_t *s, unsigned cap)
{
    return k60_pnp_match(s, cap);
}

__declspec(dllexport) unsigned fixture_escape(void *p, unsigned bytes, unsigned mode)
{
    struct a730_state s = {K60_CHIP_ID, K60_GMEM_BYTES, 0, 0, 6, mode != 0};
    if (mode == 2) s.chip = 0x43050a01;
    if (mode == 3) s.missing = UNIT_BIT(A730_GMU);
    if (mode == 4) s.gmem += 0x100000;
    if (mode == 5) s.msm_minor = 5;
    DXGKARG_ESCAPE args = {0};
    args.hDevice = &s;
    args.pPrivateDriverData = p;
    args.PrivateDriverDataSize = bytes;
    return (unsigned)A730Escape(&s, &args);
}
