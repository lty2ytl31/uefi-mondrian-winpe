// SPDX-License-Identifier: MIT
#pragma once
#include "../wddm.h"
#include "smmu.h"
#include "PongAdrenoZap.h"

// Kernel-only board services. The signed platform driver owns the shared
// resources and must retain their leases until explicit reset. No defaults.
// Use driver-owned, immutable resident copies of the database and firmware.
struct a730_board {
    void *cookie;
    int (*exclusive)(void *);  // PnP identity, rails, clocks and stream ownership
    int (*stopped)(void *);    // external reset, SMMU routes detached, DMA drained
    int (*gcc_read)(void *, uint32_t, uint32_t *);
    int (*gcc_write)(void *, uint32_t, uint32_t);
    unsigned slots[6], gmu_bank;
    PongZapOps pas;            // native interface: 0 success
    PongZapMemory reserved;
};

struct a730_windows {
    struct a730_attempt attempt;
    struct k60_smmu mmu;
    struct a730_memory mem;
    struct a730_lease lease;
    void *map[5];
    PongZapState auth;
    PongZapResult zap;
    PongZapConfig config;
    const struct a730_board *board;
    HANDLE device;
    DXGKCB_UNMAP_MEMORY unmap;
    uint32_t missing;
    unsigned used, released;
};

// Call from a serialized PASSIVE_LEVEL startup worker, never from a DPC.
// Zero-initialized nonpaged context owned by the adapter, not by the stack.
// Success only qualifies the private first write, not a functioning miniport.
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730FirstStart(struct a730_windows *, const DXGKRNL_INTERFACE *,
    const struct a730_board *, const struct a730_blob images[IMAGE_COUNT],
    const uint8_t *db, size_t db_bytes, uint32_t sequence);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730FirstRelease(struct a730_windows *);
