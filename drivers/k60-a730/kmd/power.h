// SPDX-License-Identifier: MIT
#ifndef MONDRIAN_POWER_H
#define MONDRIAN_POWER_H
#include "gmu.h"

/* Precompute from a stable kernel-owned copy of the AOP cmd-db reservation.
 * No mappings, regulator changes, trusted calls or device-ready flags. */
#define A730_DB_BYTES 0x20000u
struct a730_tables {
    uint32_t perf[58], bw[159];
};
int a730_power_tables(uint32_t chip, const uint8_t *snapshot, size_t bytes,
                      struct a730_tables *out);
#endif
