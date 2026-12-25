// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "../power.h"

// APSS DRV2 and the shared GCC are never inferred from the GPU's _CRS.
// The provider arbitrates both active TCSes, holds boot DDR bandwidth,
// and supplies the existing aggregate floor and the approved ceiling.
enum k60_bus { K60_RSC, K60_GCC };
enum k60_rail { K60_MX, K60_CX, K60_RAILS };
struct k60_limit { uint32_t address, floor, ceiling; };
struct k60_vote { uint32_t address, index; };
struct k60_access {
    void *cookie;
    int (*live)(void *);
    int (*read)(void *, enum k60_bus, uint32_t, uint32_t *);
    int (*write)(void *, enum k60_bus, uint32_t, uint32_t);
    int (*now)(void *, uint64_t *);
    int (*wait)(void *, uint32_t);
};
enum k60_power_step {
    RAIL_NEW, RAIL_INPUT, RAIL_PLL, RAIL_CAPS, RAIL_IDLE, RAIL_CLEAR,
    RAIL_PROGRAM, RAIL_TRIGGER, RAIL_ACK, RAIL_RECLAIM, RAIL_AHB, RAIL_READY
};
enum k60_power_error {
    RAIL_OK, RAIL_DENIED, RAIL_BAD_TABLE, RAIL_PARENT, RAIL_VERSION,
    RAIL_BUSY, RAIL_CONFLICT, RAIL_IO, RAIL_TIMEOUT, RAIL_CLOCK, RAIL_REUSED
};
struct k60_power {
    enum k60_power_step step;
    enum k60_power_error fault;
    uint32_t writes, revision, polls, commands[2], ack, cfg, last_offset;
    uint64_t last_us;
    struct k60_vote votes[K60_RAILS];
};
int k60_plan_votes(const uint8_t *,size_t,const struct k60_limit *,struct k60_vote *);
enum k60_power_error k60_power_on(struct k60_power *,const struct k60_access *,
    const struct k60_limit *,const uint8_t *,size_t);
int k60_pll_locked(const struct k60_access *);
int k60_supply_live(const struct k60_access *);
