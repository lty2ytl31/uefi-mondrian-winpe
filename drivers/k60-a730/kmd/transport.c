// SPDX-License-Identifier: GPL-2.0-only
// Mondrian 3e34760 mondrian.dts:17560-17565,17766-17802. The GMU range
// overlaps GPUCC and CX. This is a coverage test, not an ownership grant.
#include "a730.h"

static const struct a730_span expected[A730_IRQ] = {
    {0x03d00000, 0x40000}, {0x03d9e000, 0x1000}, {0x03d61000, 0x800},
    {0x03d68000, 0x37000}, {0x03d50000, 0x10000}, {0x0b290000, 0x10000},
    {0x03d90000, 0xa000}, {0x03da0000, 0x40000}, {0x03d40000, 0x10000}
};

uint32_t a730_missing(const struct a730_span *mem, size_t count, unsigned irqs)
{
    uint32_t missing = A730_REQUIRED;
    if (!mem || count > 64) return missing;
    for (size_t j = 0; j < count; j++) {
        uint64_t a = mem[j].start, end = a + mem[j].size;
        if (end <= a) return A730_REQUIRED;
        for (unsigned i = 0; i < A730_IRQ; i++)
            if (a <= expected[i].start && end >= expected[i].start + expected[i].size)
                missing &= ~UNIT_BIT(i);
    }
    if (irqs >= 1) missing &= ~UNIT_BIT(A730_IRQ);
    if (irqs >= 3) missing &= ~UNIT_BIT(A730_GMU_IRQS);
    return missing;
}

/* topazgpu_escape.h and drm-uapi/msm_drm.h. Never dereference an address
 * supplied in value. Consume only version and fixed-size scalar requests. */
static uint32_t get32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; i++) p[i] = (uint8_t)(value >> (i * 8));
}

enum a730_reply a730_query(const struct a730_state *s, void *packet, size_t length)
{
    uint8_t *h = packet;
    if (!h || length != 1040 || get32(h) != 0x55504754) return A730_BAD;
    uint32_t nr = get32(h + 4), n = get32(h + 8);
    if (n > 1024) return A730_BAD;
    if (nr != 0x1000 && nr != 0x40) return A730_OTHER;
    if ((nr == 0x1000 && n != 28) || (nr == 0x40 && n != 24)) return A730_BAD;
    if (!s || !s->ready || s->missing || s->msm_minor < 6 ||
        (s->chip != 0x07030002 && s->chip != 0xffff07030002ULL) ||
        s->gmem != 2097152) return A730_OFFLINE;
    uint8_t *data = h + 16;
    if (nr == 0x1000) {
        for (unsigned i = 0; i < 28; i++) data[i] = 0;
        put32(data, 1);
        put32(data + 4, s->msm_minor);
        data[12] = 'm'; data[13] = 's'; data[14] = 'm';
    } else {
        if (get32(data) != 0x10 || get32(data + 16) || get32(data + 20))
            return A730_BAD;
        uint64_t value;
        switch (get32(data + 4)) {
        case 1: value = 730; break;
        case 2: value = s->gmem; break;
        case 3: value = s->chip; break;
        case 6: value = s->gmem_base; break;
        case 0x10: value = 16; break;
        default: return A730_OTHER;
        }
        put32(data + 8, (uint32_t)value);
        put32(data + 12, (uint32_t)(value >> 32));
    }
    put32(h + 12, 0);
    return A730_OK;
}
