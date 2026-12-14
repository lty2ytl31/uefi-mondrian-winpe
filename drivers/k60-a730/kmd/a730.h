// SPDX-License-Identifier: GPL-2.0-only
#ifndef MONDRIAN_A730_H
#define MONDRIAN_A730_H
#include <stdint.h>
#include <stddef.h>

struct a730_blob { const uint8_t *p; size_t len; };
enum a730_image { SQE, GMU, MDT, B00, B01, B02, IMAGE_COUNT };
struct a730_block {
    uint32_t va, bytes, type;
    const uint8_t *data; /* NULL for a reservation */
};
struct a730_fw {
    struct a730_blob sqe, zap, metadata;
    uint32_t sqe_version, gmu_version;
    uint32_t allocations, copies;
    struct a730_block alloc[11], copy[4];
};
/* Views borrow the caller's immutable buffers. No MMIO or authentication. */
int a730_parse_fw(const struct a730_blob in[IMAGE_COUNT], struct a730_fw *out);

enum a730_unit {
    A730_CORE, A730_CX, A730_DEBUG, A730_GMU, A730_RSCC, A730_PDC,
    A730_GPUCC, A730_SMMU, A730_GMU_AO, A730_IRQ, A730_GMU_IRQS, A730_UNITS
};
#define UNIT_BIT(i) (1u << (i))
#define A730_REQUIRED (UNIT_BIT(A730_UNITS) - 1u)
struct a730_span { uint64_t start, size; };
uint32_t a730_missing(const struct a730_span *mem, size_t count, unsigned irqs);

/* A snapshot owned by the backend. Never fill this from escape input. */
struct a730_state {
    uint64_t chip, gmem, gmem_base;
    uint32_t missing, msm_minor, ready;
};
static inline int a730_backend_ready(const struct a730_state *s)
{
    return s && s->ready && !s->missing && s->msm_minor>=6 &&
           s->msm_minor<=INT32_MAX && (s->chip==0x07030002 || s->chip==0xffff07030002ULL) &&
           s->gmem==2097152 && !(s->gmem_base&4095) && s->gmem_base+s->gmem>s->gmem_base;
}
enum a730_reply { A730_OK, A730_BAD, A730_OFFLINE, A730_OTHER };
enum a730_reply a730_query(const struct a730_state *s, void *packet, size_t length);
#endif
