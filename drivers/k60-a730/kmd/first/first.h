// SPDX-License-Identifier: GPL-2.0-only
#ifndef K60_FIRST_H
#define K60_FIRST_H
#include "../power.h"
#include "../../render/frame.h"

// Fixed, kernel-only diagnostic. No escape, user submission or display handoff.
// Caller serializes the entire cold attempt and keeps all buffers pinned until
// both bus masters are quiescent. Never retry on the same hardware generation.
enum a730_buffer { CACHE, DUMMY, HFI, LOGBUF, SQE_CODE, RING, SHADOW, RESTORE, SCRATCH, NBUF };
enum a730_domain { GMU_DOMAIN, GPU_DOMAIN };
enum a730_access { READ_GPU = 1, WRITE_GPU = 2, FETCH_GPU = 4, PRIV_GPU = 8 };
struct a730_layout {
    uint32_t va, size, domain, access;
};
extern const struct a730_layout a730_layout[NBUF];
struct a730_allocation {
    uint8_t *cpu;          // Page-aligned, pinned, contiguous VA, CPU noncached
    size_t bytes;
};
struct a730_memory { struct a730_allocation buf[NBUF]; };

// All operations are kernel-private. Nonzero means success, including the
// clock, SMMU lease and PAS callbacks. Zero is a hard stop, never a fallback.
enum a730_window { ADRENO, RSC_CTRL, PDC_CTRL, GCC_CTRL };
struct a730_io {
    void *cookie;
    int (*read)(void *, enum a730_window, uint32_t byte_offset, uint32_t *);
    int (*write)(void *, enum a730_window, uint32_t byte_offset, uint32_t);
    int (*now)(void *, uint64_t *monotonic_us);
    int (*delay)(void *, uint32_t us);
    // Must hold exclusive parent rail/clock leases, CFG AHB already on,
    // masters stopped. A running or shared GPU is never taken over.
    int (*parents)(void *);
    // Lease both stopped contexts, pinned mappings, and fault observation.
    // Domain and access rights are fixed in a730_layout, no ambient mappings.
    int (*bind)(void *, const struct a730_memory *);
    int (*healthy)(void *);
    // Authenticate the verified K60 image via the trusted PAS13 provider.
    int (*zap)(void *, const struct a730_fw *);
};
enum a730_phase {
    NEW, INPUT, POWER, DMA, CM3, HFI_LINK, VOTES, HOLD, GX, CONFIG,
    ME_INIT, ZAP, SWITCH_MODE, WRITE_FENCE, OFFSCREEN, READBACK, COMPLETE
};
enum a730_failure {
    PASS, BAD_INPUT, BAD_DB, NO_LEASE, CLOCK_FAIL, BUSY, DMA_FAIL,
    MMIO_FAIL, HW_FAULT, TIME_FAIL, TIMEOUT, IMAGE_FAIL, HFI_FAIL,
    ZAP_FAIL, STALE, BAD_RESULT, REUSED, FRAME_GUARD, FRAME_COLOR
};
struct a730_attempt {
    enum a730_phase phase;
    enum a730_failure fault;
    uint32_t retain, writes, reg, observed, window, clock_phase, accepted;
    uint32_t wptr, rptr, scratch, fence, tag, seq;
    uint64_t last_us;
    struct a730_boot boot;
    struct k60_frame frame;   // snapshot copied while both DMA contexts are held
};
// Entry for a trusted adapter only, after A730Firmware has checked every blob.
// This internal engine never sets a730_state.ready or advertises a WDDM device.
enum a730_failure a730_run(struct a730_attempt *, const struct a730_io *,
    const struct a730_memory *, const struct a730_fw *, const uint8_t *db,
    size_t bytes, uint32_t sequence);
#endif
