// SPDX-License-Identifier: GPL-2.0-only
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

/* Serialized cold-start HFI transaction. Start only on a fresh stopped queue.
 * A730_RING requires a platform doorbell. Report any I/O error as A730_ABORT.
 * A730_NEED_HOLD requires a fresh OOB GPU acknowledgement from the platform.
 * Neither operation is performed here. Call at least once per timeout period.
 * Terminal failure requires an external hardware reset before queue reuse. */
enum a730_event { A730_HFI_UP, A730_POLL, A730_GPU_HELD, A730_ABORT };
enum a730_action { A730_INVALID, A730_PREPARED, A730_RING, A730_WAIT,
                   A730_NEED_HOLD, A730_ACKED, A730_FAILED };
enum a730_reason { BOOT_NONE, BOOT_DB, BOOT_QUEUE, BOOT_ORDER, BOOT_TIME,
                   BOOT_FAULT, BOOT_REPLY, BOOT_REJECTED };
struct a730_boot {
    struct a730_tables tables;
    struct a730_hfi queue;
    enum a730_action action;
    enum a730_reason reason;
    uint32_t accepted, pending, error;
    uint64_t last_us, phase_us;
};
enum a730_action a730_prepare_boot(struct a730_boot *b, const struct a730_hfi *q,
                                  uint32_t chip, const uint8_t *db, size_t length);
enum a730_action a730_advance_boot(struct a730_boot *b, enum a730_event event, uint64_t now_us);
#endif
