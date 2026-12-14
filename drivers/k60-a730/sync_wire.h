// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdint.h>

// One private envelope. No OS handles, user VAs, GPU addresses or pointers.
// Bounded relative waits. The caller owns the absolute deadline.
enum {
    K60_WAIT_NR=0x7302, K60_SYNC_NR=0x7301, K60_SYNC_V1=0x3153374b, K60_SYNC_MAX=64,
    K60_SYNC_INFO=0, K60_SYNC_CREATE=0xbf, K60_SYNC_DESTROY=0xc0,
    K60_SYNC_POLL=0xc3, K60_SYNC_RESET=0xc4, K60_SYNC_SIGNAL=0xc5,
    K60_SYNC_INITIAL=1, K60_SYNC_ALL=1, K60_SYNC_SUBMIT=2,
    K60_SYNC_AVAILABLE=4, K60_SYNC_PENDING=62
};
struct k60_sync_msg {
    uint32_t abi, op, count, flags, result;
    uint32_t handle[K60_SYNC_MAX];
};
_Static_assert(sizeof(struct k60_sync_msg)==276, "binary sync v1");
struct k60_wait_msg { struct k60_sync_msg op; uint32_t usec; };
