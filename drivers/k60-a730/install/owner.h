// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "../kmd/first/windows.h"

// Private, referenced lower-stack interface. Query in D0Entry. No IOCTL,
// registry value or user buffer can supply these addresses or callbacks.
// All callbacks are synchronous, bounded, PASSIVE_LEVEL. Acquire transfers a
// single exclusive reservation until release. The provider pins its context,
// the two noncached mappings, DDR bandwidth, SCM clocks and PAS memory. It
// must serialize both active sets, mask/own the three GPU interrupts, exclude
// competing bus masters and hold a fresh cold generation for this client.
static const GUID K60_BOARD_V2 =
    {0xc10b384e,0x82ef,0x4019,{0x91,0x80,0x79,0xd5,0x73,0x36,0x10,0x23}};
// Never accept the old 1022 provider: it cannot prove DMA drain.
// This distinct interface can only lease clocks for one CX diagnostic.
static const GUID K60_CX_PROBE =
    {0xc10b384e,0x82ef,0x4019,{0x91,0x80,0x79,0xd5,0x73,0x36,0x10,0x24}};
struct k60_region {
    volatile ULONG *cpu;
    uint64_t physical, bytes;
};
struct k60_grant {
    uint32_t model, sequence, slots[6], gmu_bank;
    struct k60_limit limits[K60_RAILS];
    struct k60_region rsc, gcc;
    PongZapOps pas;
    PongZapMemory reserved;
    struct a730_span command_db;
};
struct k60_owner {
    INTERFACE header;
    NTSTATUS (*acquire)(PVOID, struct k60_grant *, ULONG);
    int (*live)(PVOID);   // lock-free check, valid for every MMIO
    // Stop both masters and PAS, detach routes, drain DMA and restore
    // aggregate votes and clocks. Also handle removal without client MMIO.
    NTSTATUS (*recover)(PVOID);
    int (*stopped)(PVOID);
    void (*release)(PVOID);
};
_Static_assert(sizeof(struct k60_owner)==72 && sizeof(struct k60_grant)==192,
               "K60 owner v2 ARM64 ABI");
