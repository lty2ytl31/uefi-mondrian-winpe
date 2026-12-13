// SPDX-License-Identifier: GPL-2.0-only
// Test-only WDK and D3DKMT fixtures. Linked only into the offline emulator.
#include "../kmd/wddm.h"
#include "../kmd/gmu.h"
#include "../kmd/power.h"
#include "../adapter.h"

_Static_assert(sizeof(struct a730_boot) <= 4096, "test page holds boot state");
__declspec(dllexport) unsigned fixture_boot(struct a730_boot *b, uint32_t *page,
                                            uint32_t chip, const uint8_t *db, size_t size)
{
    struct a730_hfi q;
    if (!a730_hfi_init(&q, page, A730_HFI_BYTES, 0x60002000)) return 0;
    return a730_prepare_boot(b, &q, chip, db, size);
}

__declspec(dllexport) unsigned fixture_step(struct a730_boot *b, unsigned ev, uint64_t now)
{
    return a730_advance_boot(b, (enum a730_event)ev, now);
}

__declspec(dllexport) unsigned fixture_reason(const struct a730_boot *b)
{
    return b->reason;
}

static NTSTATUS APIENTRY device_info(HANDLE arg, PDXGK_DEVICE_INFO info)
{
    info->TranslatedResourceList = (PCM_RESOURCE_LIST)arg;
    return STATUS_SUCCESS;
}

__declspec(dllexport) unsigned fixture_map(const struct a730_span *mem, unsigned count, unsigned interrupts)
{
    return a730_missing(mem,count,interrupts);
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
        {0x03d68000, 0x37000}, {0x03d50000, 0x10000}, {0x0b290000, 0x10000},
        {0x03da0000, 0x40000}, {0x03d40000, 0x10000}
    };
    for (unsigned i = 0; i < (mode == 0 ? 3u : 8u); i++) {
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
    if (mode == 4) parts->PartialDescriptors[9].Flags = CM_RESOURCE_INTERRUPT_LATCHED;
    if (mode == 5) {
        parts->PartialDescriptors[3].u.Memory.Start.QuadPart += 0x2000;
        parts->PartialDescriptors[3].u.Memory.Length -= 0x2000;
    }
    if (mode == 6) parts->PartialDescriptors[7].u.Memory.Length--;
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

__declspec(dllexport) unsigned fixture_stage(const struct a730_blob *in, uint8_t *p, size_t n)
{
    struct a730_fw fw;
    struct a730_gmu g;
    if (!NT_SUCCESS(A730Firmware(in, &fw)) || !a730_stage(&fw, p, n, &g)) return 0;
    if (g.count != 6 || g.copies != 3 || g.tcm[0].offset != 0x6d000 ||
        g.tcm[1].offset != 0x74f98 || g.tcm[2].offset != 0x74fdc ||
        g.region[0].va != 0x4000 || g.region[4].va != 0x60000000 ||
        !g.region[4].persistent || !g.region[5].persistent) return 0;
    return g.bytes;
}

__declspec(dllexport) int fixture_hfi(uint32_t *page)
{
    struct a730_hfi q;
    const uint32_t va = 0x60002000;
    if (a730_hfi_init(&q, page, A730_HFI_BYTES, va - 4096) ||
        a730_hfi_init(&q, page, 256, va) ||
        !a730_hfi_init(&q, page, A730_HFI_BYTES, va)) return 1;
    if (page[1] != 210 || page[7] != va + 848 || page[32] != 0x2802) return 2;
    uint32_t packet[] = {0x00300501, 2, 3, 4, 5};
    uint32_t *cmd = page + 212, *rsp = cmd + 1024;
    page[16] = page[17] = 1020;
    if (a730_send(&q, packet, 5) != HFI_OK || page[17] != 4 ||
        cmd[1020] != packet[0] || cmd[0] != 5 || cmd[3] != 0xfafafafa) return 3;
    page[16] = 12;
    if (a730_send(&q, packet, 5) != HFI_FULL ||
        a730_send(&q, packet, 4) != HFI_BAD_FRAME || page[17] != 4) return 4;
    uint32_t data[8], words;
    if (a730_receive(&q, 1, data, 8, &words) != HFI_EMPTY || words) return 5;
    page[28] = 1020;
    page[29] = 4;
    rsp[1020] = 0x00310501;
    rsp[0] = 0xabc;
    if (a730_receive(&q, 1, data, 4, &words) != HFI_TOO_SMALL || page[28] != 1020 ||
        a730_receive(&q, 1, data, 8, &words) != HFI_OK || page[28] != 4 ||
        words != 5 || data[4] != 0xabc) return 6;
    page[29] = 8;
    rsp[4] = 0x00310501;
    if (a730_receive(&q, 1, data, 8, &words) != HFI_BAD_FRAME || page[28] != 4) return 7;
    page[29] = 1024;
    if (a730_receive(&q, 1, data, 8, &words) != HFI_BAD_FRAME) return 8;
    return 0;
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

__declspec(dllexport) unsigned fixture_caps(void *p, unsigned mode)
{
    struct a730_state s = {K60_CHIP_ID, K60_GMEM_BYTES, 0, 0, 6, 1};
    struct k60_caps caps = {K60_CAPS_TAG, 1, K60_CHIP_ID, K60_CAP_D3D11,
                             K60_GMEM_BYTES, 1000000, 4096, 8192};
    DXGKARG_QUERYADAPTERINFO q = {0};
    q.Type = DXGKQAITYPE_UMDRIVERPRIVATE;
    q.pOutputData = p;
    q.OutputDataSize = sizeof(caps);
    switch (mode) {
    case 1: s.ready = 0; break;
    case 2: s.missing = UNIT_BIT(A730_SMMU); break;
    case 3: caps.chip = 0x43050a01; break;
    case 4: caps.va_start = 0xfffffffffffff000ULL; break;
    case 5: caps.api = 0; break;
    case 6: caps.max_hz = 0; break;
    case 7: q.OutputDataSize--; break;
    case 8: caps.api = K60_CAP_D3D12; break;
    }
    return (unsigned)A730AdapterCaps(&s,&caps,&q);
}
