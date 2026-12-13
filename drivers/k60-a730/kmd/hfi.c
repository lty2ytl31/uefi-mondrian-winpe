// SPDX-License-Identifier: GPL-2.0-only
// GEN7 HFI layout. KGSL 9ae3998 adreno_hfi.h:11-39,365-373,418-490,
// adreno_gen7_hfi.c:35-145,184-219. All offsets except VA are in dwords.
#include "gmu.h"

enum { HEADER = 6, STRIDE = 12, TABLE = HEADER + 17 * STRIDE,
       RINGS = (TABLE + 3) & ~3, WORDS = 1024, MASK = WORDS - 1 };
_Static_assert((RINGS + 3 * WORDS) * 4 <= A730_HFI_BYTES, "HFI allocation");

static void barrier(void)
{
    // The CPU and GMU are separate observers. Order payload vs index.
    __asm__ volatile("dmb sy" ::: "memory");
}

int a730_hfi_init(struct a730_hfi *hfi, volatile uint32_t *words, size_t bytes, uint32_t va)
{
    if (!hfi) return 0;
    *hfi = (struct a730_hfi){0};
    if (!words || bytes < A730_HFI_BYTES || ((uintptr_t)words & 15) ||
        (va & 4095) || va < 0x60002000 || va > 0x80000000 - A730_HFI_BYTES) return 0;
    for (unsigned i = 0; i < A730_HFI_BYTES / 4; i++) words[i] = 0;
    words[1] = TABLE;
    words[2] = HEADER;
    words[3] = STRIDE;
    words[4] = words[5] = 3;
    for (unsigned i = 0; i < 3; i++) {
        volatile uint32_t *q = words + HEADER + STRIDE*i;
        q[0] = 1;
        q[1] = va + (RINGS + i*WORDS)*4;
        q[2] = i | ((i == 2 ? 40u : 10u) << 8);
        q[3] = WORDS;
    }
    barrier();
    *hfi = (struct a730_hfi){words, va};
    return 1;
}

static int indices(const struct a730_hfi *hfi, unsigned i, uint32_t *rd, uint32_t *wr)
{
    if (!hfi || !hfi->words || i >= 3) return 0;
    volatile uint32_t *q = hfi->words + HEADER + STRIDE*i;
    *rd = q[10];
    *wr = q[11];
    barrier();
    volatile uint32_t *t = hfi->words;
    return t[0] == 0 && t[1] == TABLE && t[2] == HEADER && t[3] == STRIDE &&
           t[4] == 3 && t[5] == 3 && q[2] == ((i == 2 ? 40u : 10u) << 8 | i) &&
           q[0] == 1 && q[1] == hfi->va + (RINGS + i*WORDS)*4 &&
           q[3] == WORDS && *rd < WORDS && *wr < WORDS && !((*rd | *wr) & 3);
}

int a730_hfi_idle(const struct a730_hfi *hfi)
{
    uint32_t rd, wr;
    for (unsigned q = 0; q < 3; q++)
        if (!indices(hfi, q, &rd, &wr) || rd != wr) return 0;
    return 1;
}

enum a730_hfi_status a730_send(const struct a730_hfi *hfi, const uint32_t *msg, unsigned words)
{
    uint32_t rd, wr;
    if (!msg || !words || words > 255 || ((msg[0] >> 8) & 255) != words ||
        ((msg[0] >> 16) & 15) || !indices(hfi, 0, &rd, &wr)) return HFI_BAD_FRAME;
    unsigned advance = (words + 3) & ~3u;
    if (advance > ((rd - wr - 1) & MASK)) return HFI_FULL;
    volatile uint32_t *data = hfi->words + RINGS;
    for (unsigned i = 0; i < advance; i++)
        data[(wr+i) & MASK] = i < words ? msg[i] : 0xfafafafa;
    barrier();
    hfi->words[HEADER+11] = (wr + advance) & MASK;
    barrier();
    return HFI_OK;
}

enum a730_hfi_status a730_receive(const struct a730_hfi *hfi, unsigned queue,
                                  uint32_t *out, unsigned capacity, unsigned *words)
{
    uint32_t rd, wr;
    if (!words) return HFI_BAD_FRAME;
    *words = 0;
    if (!out || !queue || !indices(hfi, queue, &rd, &wr)) return HFI_BAD_FRAME;
    if (rd == wr) return HFI_EMPTY;
    volatile uint32_t *data = hfi->words + RINGS + queue*WORDS;
    uint32_t first = data[rd];
    unsigned n = (first >> 8) & 255, advance = (n+3) & ~3u;
    if (!n || advance > ((wr - rd) & MASK) || (((first >> 16) & 15) == 1 && n < 2))
        return HFI_BAD_FRAME;
    if (n > capacity) return HFI_TOO_SMALL;
    out[0] = first;
    for (unsigned i = 1; i < n; ++i) out[i] = data[(rd+i) & MASK];
    barrier();
    hfi->words[HEADER + queue*STRIDE + 10] = (rd + advance) & MASK;
    barrier();
    *words = n;
    return HFI_OK;
}
