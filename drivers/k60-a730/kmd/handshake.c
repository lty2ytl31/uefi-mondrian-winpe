// SPDX-License-Identifier: GPL-2.0-only
// KGSL 9ae3998 adreno_gen7_hfi.c:236-256,310-386,737-779,
// adreno_gen7_gmu.c:1276-1314. OOB gate: UniXNU-mondrian 76552b8,
// drivers/PongAdreno/PongAdrenoGmu.c:188-274. No register access here.
#include "power.h"

static enum a730_action fail(struct a730_boot *b, enum a730_reason why)
{
    b->reason = why;
    b->action = A730_FAILED;
    return b->action;
}

enum a730_action a730_prepare_boot(struct a730_boot *b, const struct a730_hfi *q,
                                  uint32_t chip, const uint8_t *db, size_t length)
{
    // Caller allocates a zero-initialized instance per cold boot.
    if (!b || b->action != A730_INVALID) return A730_INVALID;
    *b = (struct a730_boot){0};
    if (!a730_hfi_idle(q)) return fail(b, BOOT_QUEUE);
    if (!a730_power_tables(chip, db, length, &b->tables)) return fail(b, BOOT_DB);
    b->queue = *q;
    b->action = A730_PREPARED;
    return b->action;
}

static enum a730_action publish(struct a730_boot *b)
{
    uint32_t msg[160];
    unsigned id, n;
    const uint32_t *data = 0;
    // 13 enabled levels + off, initial-pwrlevel=11, bus-freq=2.
    static const uint32_t vote[3] = {1, 14 - 11 - 1, 2};
    static const uint32_t core = 0;
    switch (b->accepted) {
    case 0: id = 4;  n = 58;  data = b->tables.perf; break;
    case 1: id = 3;  n = 159; data = b->tables.bw; break;
    case 2: id = 14; n = 1;   data = &core; break;
    case 3: id = 30; n = 3;   data = vote; break;
    case 4: id = 10; n = 0;   break;
    default: return fail(b, BOOT_ORDER);
    }
    msg[0] = ((b->accepted + 1) << 20) | ((n + 1) << 8) | id;
    for (unsigned i = 0; i < n; i++) msg[i + 1] = data[i];
    if (a730_send(&b->queue, msg, n + 1) != HFI_OK) return fail(b, BOOT_QUEUE);
    b->pending = msg[0];
    b->phase_us = b->last_us;
    b->action = A730_WAIT;
    return A730_RING;
}

enum a730_action a730_advance_boot(struct a730_boot *b, enum a730_event event, uint64_t now_us)
{
    if (!b || !b->action) return A730_INVALID;
    if (b->action == A730_FAILED) return b->action;
    if (event == A730_ABORT) return fail(b, BOOT_FAULT);
    if (b->action == A730_ACKED) return b->action;
    if (now_us < b->last_us || (b->action != A730_PREPARED &&
            now_us - b->phase_us >= 1000000)) return fail(b, BOOT_TIME);
    b->last_us = now_us;
    if (b->action == A730_PREPARED || b->action == A730_NEED_HOLD) {
        if (event != (b->action == A730_PREPARED ? A730_HFI_UP : A730_GPU_HELD))
            return fail(b, BOOT_ORDER);
        if (!a730_hfi_idle(&b->queue)) return fail(b, BOOT_QUEUE);
        return publish(b);
    }
    if (event != A730_POLL || b->action != A730_WAIT || !b->pending)
        return fail(b, BOOT_ORDER);
    // At most one packet per callback. KGSL adreno_hfi.h:13-14,434-439,471-492.
    uint32_t reply[35];
    unsigned n;
    enum a730_hfi_status status = a730_receive(&b->queue, 1, reply, 35, &n);
    if (status == HFI_EMPTY) return A730_WAIT;
    if (status != HFI_OK) return fail(b, BOOT_QUEUE);
    if ((reply[0] & 255) == 100) return fail(b, BOOT_FAULT);
    // Only the optional RECORD bit may differ in the echoed request.
    if (n < 3 || ((reply[0] >> 16) & 15) != 1 ||
        ((reply[1] ^ b->pending) & ~(1u << 19))) return fail(b, BOOT_REPLY);
    b->error = reply[2];
    if (b->error) return fail(b, BOOT_REJECTED);
    b->accepted++;
    b->pending = 0;
    if (b->accepted < 4) return publish(b);
    b->phase_us = now_us;
    // ACK of the default vote is not permission to take over the GPU.
    b->action = b->accepted == 4 ? A730_NEED_HOLD : A730_ACKED;
    return b->action;
}
