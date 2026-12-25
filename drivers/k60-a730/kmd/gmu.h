// SPDX-License-Identifier: GPL-2.0-only
#ifndef MONDRIAN_GMU_H
#define MONDRIAN_GMU_H
#include "a730.h"

/* RAM owned by the caller, page-granular GPU virtual addresses only. */
struct a730_region {
    uint8_t *cpu;
    uint32_t va, size, persistent;
};
struct a730_tcm {
    uint32_t offset; /* byte offset from the GPU base, never a host pointer */
    struct a730_blob bytes;
};
struct a730_gmu {
    struct a730_region region[6];
    struct a730_tcm tcm[3];
    uint32_t count, copies, bytes;
};

/* Use only with output of A730Firmware. No mappings, resets or writes to hardware. */
int a730_stage(const struct a730_fw *fw, uint8_t *arena, size_t length, struct a730_gmu *out);

/* HFI v2, one producer/consumer per queue. Caller must serialize access,
 * provide a coherent shared mapping and signal the doorbell after enqueue. */
#define A730_HFI_BYTES 16384u
enum a730_hfi_status { HFI_OK, HFI_EMPTY, HFI_FULL, HFI_BAD_FRAME, HFI_TOO_SMALL };
struct a730_hfi {
    volatile uint32_t *words;
    uint32_t va;
};
int a730_hfi_init(struct a730_hfi *hfi, volatile uint32_t *words, size_t bytes, uint32_t va);
int a730_hfi_idle(const struct a730_hfi *hfi);
enum a730_hfi_status a730_send(const struct a730_hfi *hfi, const uint32_t *msg, unsigned words);
enum a730_hfi_status a730_receive(const struct a730_hfi *hfi, unsigned queue,
                                  uint32_t *out, unsigned capacity, unsigned *words);
#endif
