// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "wddm.h"
#include "../sync_wire.h"

// Nonpaged, private to one DXGK device. Initialize before publishing it.
// Drain outstanding workers and escapes before teardown. No global handle
// table. Do not reinitialize a live context or copy one between clients.
struct a730_sync {
    EX_PUSH_LOCK lock;
    HANDLE device;
    uint64_t serial;
    struct a730_waiter *waiters;
    unsigned sleepers;
    struct a730_point {
        uint32_t generation, state;
        uint64_t flight;
    } slots[K60_SYNC_MAX];
};
_IRQL_requires_(PASSIVE_LEVEL)
void A730SyncInit(struct a730_sync *, HANDLE device);
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730SessionEscape(struct a730_sync *,const struct a730_state *,const DXGKARG_ESCAPE *);
_IRQL_requires_(PASSIVE_LEVEL)
uint64_t A730SyncArm(struct a730_sync *,uint32_t handle);
_IRQL_requires_(PASSIVE_LEVEL)
int A730SyncFinish(struct a730_sync *,uint32_t handle,uint64_t ticket,int success);
