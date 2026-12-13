// SPDX-License-Identifier: GPL-2.0-only
// KGSL 9ae3998 kgsl_gmu_core.c:653-677, adreno_gen7_gmu.c:490-548,
// gen7_reg.h:1131-1132. Prepare the cold-boot memory image in regular RAM.
#include "gmu.h"

int a730_stage(const struct a730_fw *fw, uint8_t *arena, size_t length, struct a730_gmu *out)
{
    struct a730_gmu g = {0};
    if (!out) return 0;
    *out = g;
    if (!fw || !arena || ((uintptr_t)arena & 4095) || fw->allocations != 11 ||
        fw->copies != 4 || fw->gmu_version != 0x40000007) return 0;

    for (unsigned i = 0; i < fw->allocations; ++i) {
        const struct a730_block *b = &fw->alloc[i];
        uint64_t end = (uint64_t)b->va + b->bytes;
        if (!b->bytes || b->data) return 0;
        if (end <= 0x4000 || (b->va >= 0x10004000 && end <= 0x10008000))
            continue; /* TCM resides inside the microcontroller */
        if ((b->va & 4095) || g.count >= 6 ||
            !((b->type == 1 && b->va >= 0x4000 && end <= 0x1000000) ||
              (b->type == 7 && b->va >= 0x60000000 && end <= 0x80000000))) return 0;
        uint32_t size = (b->bytes + 4095) & ~4095u;
        if (size > length - g.bytes) return 0;
        for (unsigned j = 0; j < g.count; ++j) {
            const struct a730_region *r = &g.region[j];
            if (r->va < b->va + size && b->va < r->va + r->size) return 0;
        }
        g.region[g.count++] = (struct a730_region){arena + g.bytes, b->va, size, b->type == 7};
        g.bytes += size;
    }
    if (g.count != 6) return 0;
    uint8_t *cache = NULL;
    struct a730_blob bytes = {0};
    for (unsigned i = 0; i < fw->copies; ++i) {
        const struct a730_block *b = &fw->copy[i];
        if (!b->data || !b->bytes || ((b->va | b->bytes) & 3)) return 0;
        uint64_t end = (uint64_t)b->va + b->bytes;
        if (end <= 0x4000 || (b->va >= 0x10004000 && end <= 0x10008000)) {
            if (g.copies == 3) return 0;
            uint32_t offset = end <= 0x4000 ? 0x1b400u * 4 + b->va
                                             : 0x1c400u * 4 + (b->va - 0x10004000);
            g.tcm[g.copies++] = (struct a730_tcm){offset, {b->data, b->bytes}};
        } else {
            if (cache) return 0;
            for (unsigned j = 0; j < g.count; ++j) {
                const struct a730_region *r = &g.region[j];
                if (!r->persistent && b->va >= r->va && end <= r->va + r->size) {
                    cache = r->cpu + (b->va - r->va);
                    bytes = (struct a730_blob){b->data, b->bytes};
                    break;
                }
            }
            if (!cache) return 0;
        }
    }
    if (g.copies != 3 || !cache) return 0;
    for (size_t i = 0; i < g.bytes; ++i) arena[i] = 0;
    for (size_t i = 0; i < bytes.len; ++i) cache[i] = bytes.p[i];
    *out = g;
    return 1;
}
