// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "../wddm.h"
#include "../binary.h"
#include "smmu.h"
#include "rails.h"
#include "PongAdrenoZap.h"

// Kernel-only board services. The signed platform driver owns the shared
// resources and must retain their leases until explicit reset. No defaults.
// Use driver-owned immutable resident firmware. Power data comes from ACPI.
struct a730_board {
    void *cookie;
    int (*exclusive)(void *);  // PnP identity, rails, clocks and stream ownership
    int (*stopped)(void *);    // external reset, SMMU routes detached, DMA drained
    int (*gcc_read)(void *, uint32_t, uint32_t *);
    int (*gcc_write)(void *, uint32_t, uint32_t);
    unsigned slots[6], gmu_bank;
    PongZapOps pas;            // native interface: 0 success
    PongZapMemory reserved;
    struct a730_span command_db;
};

struct a730_windows {
    struct a730_attempt attempt;
    struct k60_power power;
    struct k60_access parent;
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
    struct a730_job *retained;
    uint32_t job_serial;
};

// Call from a serialized PASSIVE_LEVEL startup worker, never from a DPC.
// Zero-initialized nonpaged context owned by the adapter, not by the stack.
// Success qualifies the private write and offscreen test only.
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730FirstStart(struct a730_windows *, const DXGKRNL_INTERFACE *,
    const struct a730_board *, const struct a730_blob images[IMAGE_COUNT],
    uint32_t sequence);

// A private, fixed first frame. Never call this from the escape callback.
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730FirstSynced(struct a730_sync *,uint32_t handle,struct a730_windows *,
    const DXGKRNL_INTERFACE *,const struct a730_board *,
    const struct a730_blob images[IMAGE_COUNT],uint32_t sequence);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730FirstRelease(struct a730_windows *);

// The KMDF caller verifies the complete translated resource set and raw
// interrupt identities. Shared windows remain leased by the board owner.
struct k60_supply {
    unsigned probe_only;
    struct k60_limit limits[K60_RAILS];
    const uint8_t *oem7; // PnP lifetime snapshot, compared before MMIO mapping
    int (*read)(void *,enum k60_bus,uint32_t,uint32_t *);
    int (*write)(void *,enum k60_bus,uint32_t,uint32_t);
};
int A730ExactResources(const struct a730_span *,unsigned);
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730ColdStart(struct a730_windows *, const struct a730_board *,
    const struct k60_supply *, const struct a730_blob images[IMAGE_COUNT], uint32_t);

#include "../../ib_wire.h"
// Trusted serialized PASSIVE_LEVEL worker, with locked kernel buffers.
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730SubmitIB(struct a730_windows *,const struct k60_ib *,struct k60_pixels *);

// Serialized worker only. Upload is private nonpaged shadow storage.
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730QueuePresent(struct a730_windows *,A730_POST *,
    const DXGKARG_PRESENT_DISPLAYONLY *,volatile UINT32 *,SIZE_T);

// The owning miniport serializes this adapter's PnP and queue operations.
// Do not share the GPU with the separate KMDF diagnostics installation.
typedef struct {
    struct a730_windows *gpu;
    A730_POST *post;
    volatile UINT32 *upload;
    SIZE_T bytes;
    volatile LONG busy;
    UINT32 generation;
} A730_DISPLAY;

NTSTATUS A730DisplayStart(A730_DISPLAY *,const DXGKRNL_INTERFACE *);
NTSTATUS A730DisplayStop(A730_DISPLAY *,DXGK_DISPLAY_INFORMATION *);
DXGKDDI_PRESENTDISPLAYONLY A730PresentDisplayOnly;
NTSTATUS A730RegisterDisplay(PDRIVER_OBJECT,PUNICODE_STRING,PKMDDOD_INITIALIZATION_DATA);

// Trusted in-kernel owner pins the GPU, staging and callbacks from attach
// until successful detach or panel stop. Exclusive use, no callback reentry.
// Recovery must synchronously stop the engine and drain all DMA.
typedef struct {
    struct a730_windows *gpu;
    volatile UINT32 *upload;
    SIZE_T bytes;
    BOOLEAN (*recover)(struct a730_windows *);
} A730_PANEL_QUEUE;
NTSTATUS A730PanelAttach(HANDLE,const A730_PANEL_QUEUE *);
NTSTATUS A730PanelDetach(HANDLE,struct a730_windows *);
