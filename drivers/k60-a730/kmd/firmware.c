// SPDX-License-Identifier: GPL-2.0-only
// Qualcomm KGSL 9ae3998 adreno_gen7_gmu.c:27-56,489-542,1054-1080
// and adreno.c:117-128,268-276. Pinned Mondrian GMU 4.0.7 only.
#include "a730.h"

static uint32_t u32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int matches(const uint8_t *a, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

static int append(struct a730_block *list, uint32_t *count, uint32_t limit,
                  struct a730_block b)
{
    uint64_t end = (uint64_t)b.va + b.bytes;
    if (*count >= limit || !b.bytes || ((b.va | b.bytes) & 3)) return 0;
    for (uint32_t i = 0; i < *count; i++)
        if (list[i].va < end && b.va < (uint64_t)list[i].va + list[i].bytes)
            return 0;
    list[(*count)++] = b;
    return 1;
}

static int parse_gmu(struct a730_blob image, struct a730_fw *fw)
{
    while (image.len) {
        if (image.len < 16) return 0;
        const uint8_t *h = image.p;
        uint32_t va = u32(h), n = u32(h + 4), t = u32(h + 8), value = u32(h + 12);
        if (n > image.len - 16) return 0;
        uint32_t bytes = n ? n : value;
        uint64_t end = (uint64_t)va + bytes;
        int itcm = end <= 0x4000, cache = va >= 0x4000 && end <= 0x1000000;
        int dtcm = va >= 0x10004000 && end <= 0x10008000;
        int persistent = va >= 0x60000000 && end <= 0x80000000;
        struct a730_block b = { va, bytes, t, n ? h + 16 : NULL };
        if (!n) {
            if (fw->copies || !((t == 1 && (itcm || cache || dtcm)) ||
                                (t == 7 && persistent))) return 0;
            if (!append(fw->alloc, &fw->allocations, 11, b)) return 0;
        } else {
            if (!(itcm || cache || dtcm) || t != 0xefbeadde || value != t) return 0;
            if (cache) {
                uint32_t i = 0;
                for (; i < fw->allocations; i++)
                    if (va >= fw->alloc[i].va && end <= (uint64_t)fw->alloc[i].va + fw->alloc[i].bytes)
                        break;
                if (i == fw->allocations) return 0;
            }
            if (!append(fw->copy, &fw->copies, 4, b)) return 0;
            if (va == 0x10007fdc && n == 24) fw->gmu_version = u32(b.data + 4);
        }
        image.p += 16 + (size_t)n;
        image.len -= 16 + (size_t)n;
    }
    return fw->allocations == 11 && fw->copies == 4 && fw->gmu_version == 0x40000007;
}

/* Verify the split ELF layout. Secure-world authentication is still required. */
static int parse_zap(const struct a730_blob *in, struct a730_fw *fw)
{
    const uint8_t *elf = in[B00].p;
    if (in[B00].len != 52 + 3 * 32 || in[MDT].len < in[B00].len ||
        in[MDT].len - in[B00].len != in[B02].len ||
        !matches(elf, in[MDT].p, in[B00].len) ||
        !matches(in[B02].p, in[MDT].p + in[B00].len, in[B02].len)) return 0;
    if (u32(elf) != 0x464c457f || u32(elf+4) != 0x00010101 ||
        u32(elf+16) != 0x00a40002 || u32(elf+28) != 52 ||
        u32(elf+40) != 0x00200034 || u32(elf+44) != 3) return 0;
    const uint8_t *head = elf + 52, *load = head + 32, *hash = load + 32;
    if (u32(head) || u32(head+16) != in[B00].len || u32(load) != 1 ||
        u32(load+12) != 0x1000 || u32(load+16) != in[B01].len ||
        u32(load+20) < in[B01].len || u32(load+20) > 0x2000 ||
        u32(load+24) != 0x08000007 || u32(hash) || u32(hash+24) != 0x02000000 ||
        u32(hash+16) != in[B02].len) return 0;
    fw->zap = in[B01];
    fw->metadata = in[MDT];
    return 1;
}

int a730_parse_fw(const struct a730_blob *in, struct a730_fw *out)
{
    if (!out) return 0;
    *out = (struct a730_fw){0};
    if (!in) return 0;
    for (unsigned i = 0; i < IMAGE_COUNT; i++)
        if (!in[i].p || !in[i].len || in[i].len > 1024 * 1024) return 0;
    struct a730_fw fw = {0};
    if (in[SQE].len < 16 || (in[SQE].len & 3) || u32(in[SQE].p)) return 0;
    fw.sqe = (struct a730_blob){in[SQE].p + 4, in[SQE].len - 4};
    fw.sqe_version = u32(fw.sqe.p);
    if ((fw.sqe_version & 15) == 10)
        fw.sqe_version = (fw.sqe_version & ~0xfffu) | ((u32(fw.sqe.p+8) >> 12) & 0xfff);
    if (fw.sqe_version != 0x01730158 || !parse_gmu(in[GMU], &fw) || !parse_zap(in, &fw))
        return 0;
    *out = fw;
    return 1;
}
