// SPDX-License-Identifier: GPL-2.0-only
// Data layout: Linux v6.17 drivers/soc/qcom/cmd-db.c:21-124.
// Board OPPs: mondrian.dts:17560-17721 and sm8475-xiaomi-mondrian-gpu.dtsi:27-103.
// Policy: KGSL 9ae3998 adreno_rpmh.c:14-148,192-244, adreno_gen7_rpmh.c:29-207.
#include "power.h"

enum resource { GFX, MX, CX, SH0, MC0, ACV, CN0, COUNT };
static const char names[COUNT][8] = {"gfx.lvl", "mx.lvl", "cx.lvl", "SH0", "MC0", "ACV", "CN0"};
struct resource_data { const uint8_t *data; uint32_t address, len; };
struct directory { uint32_t begin, end, data, id; };

static uint32_t u16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }

static int decode(const uint8_t *db, struct resource_data *r)
{
    if (!u32(db) || u32(db + 4) != 0x0c0330db) return 0;
    struct directory dir[8];
    unsigned rows = 0;
    for (; rows < 8; rows++) {
        const uint8_t *h = db + 8 + 16 * rows;
        if (!u16(h)) break;
        struct directory *row = &dir[rows];
        row->id = u16(h);
        row->begin = 144 + u16(h + 2);
        row->end = row->begin + 24 * u16(h + 6);
        row->data = 144 + u16(h + 4);
        if (row->end > A730_DB_BYTES) return 0;
        for (unsigned k = 0; k < rows; k++)
            if (row->begin < dir[k].end && dir[k].begin < row->end) return 0;
    }
    unsigned seen = 0;
    for (unsigned i = 0; i < rows; i++) {
        for (unsigned off = dir[i].begin; off < dir[i].end; off += 24) {
            const uint8_t *e = db + off;
            for (unsigned j = 0; j < COUNT; j++) {
                unsigned k = 0;
                while (k < 8 && e[k] == (uint8_t)names[j][k]) k++;
                if (k != 8) continue;
                uint32_t a = u32(e + 16), n = u16(e + 20), start = dir[i].data + u16(e + 22);
                if ((seen & (1u << j)) || dir[i].id != (j < SH0 ? 3u : 5u) ||
                    ((a >> 16) & 7) != dir[i].id || (a & 3) || !n ||
                    start > A730_DB_BYTES || n > A730_DB_BYTES - start) return 0;
                for (k = 0; k < rows; k++)
                    if (start < dir[k].end && dir[k].begin < start + n) return 0;
                for (k = 0; k < COUNT; k++)
                    if ((seen & (1u << k)) && r[k].address == a) return 0;
                r[j] = (struct resource_data){db + start, a, n};
                seen |= 1u << j;
                break;
            }
        }
    }
    return seen == ((1u << COUNT) - 1);
}

/* Keep only populated ARC entries. The wire format has byte-sized indices. */
static int trim(struct resource_data *r)
{
    if ((r->len & 1) || r->len > 512 || u16(r->data)) return 0;
    while (r->len > 2 && !u16(r->data + r->len - 2)) r->len -= 2;
    for (unsigned i = 2; i < r->len; i += 2)
        if (!u16(r->data + i) || u16(r->data + i) < u16(r->data + i - 2)) return 0;
    return r->len > 2;
}

static int arc(const struct resource_data *rail, const struct resource_data *mx,
               unsigned level, uint32_t *vote)
{
    unsigned i = 0, j = 0;
    while (i < rail->len && u16(rail->data + i) < level) i += 2;
    if (i == rail->len) return 0;
    unsigned rounded = u16(rail->data + i);
    while (j + 2 < mx->len && u16(mx->data + j) < rounded) j += 2;
    *vote = (rounded << 16) | ((j / 2) << 8) | (i / 2);
    return 1;
}

static int bandwidth(const struct resource_data *r, uint32_t *bw)
{
    static const uint32_t ddr[] = {
        0, 781250, 1761718, 2136718, 2660156, 3000000, 6074218, 6671875,
        8171875, 10687500, 12484375, 13085937
    };
    static const unsigned widths[] = {16, 4, 0, 4};
    bw[0] = 12; bw[1] = 1; bw[2] = 3;
    for (unsigned i = SH0; i <= CN0; i++)
        if (r[i].len != 8 || r[i].data[7]) return 0;
    for (unsigned i = SH0; i <= CN0; i++) {
        const uint8_t *aux = r[i].data;
        unsigned width = widths[i - SH0], unit = u32(aux), link = u16(aux + 4);
        if (width && (!unit || !link)) return 0;
        unsigned cnoc = i == CN0, column = cnoc ? 0 : i - SH0;
        unsigned commit = i >= ACV || aux[6] != r[i + 1].data[6];
        if (commit) bw[cnoc ? 3 : 4] |= 1u << column;
        bw[(cnoc ? 5 : 23) + column] = r[i].address;
        for (unsigned j = 0; j < (cnoc ? 2u : 12u); j++) {
            uint32_t word = commit << 30;
            if (j) {
                uint64_t rate = cnoc ? 100 : ddr[j];
                uint64_t peak = width ? (rate * link / width) * 1000 / unit : 8;
                if (!peak) peak = 1;
                if (peak > 0x3fff) peak = 0x3fff;
                word |= 0x20000000 | (uint32_t)peak;
            }
            bw[(cnoc ? 11 + 6*j : 31 + 8*j) + column] = word;
        }
    }
    return 1;
}

int a730_power_tables(uint32_t chip, const uint8_t *snapshot, size_t bytes,
                      struct a730_tables *out)
{
    if (!out) return 0;
    *out = (struct a730_tables){0};
    if (chip != 0x07030002 || !snapshot || bytes != A730_DB_BYTES) return 0;
    struct resource_data r[COUNT];
    if (!decode(snapshot, r) || !trim(&r[GFX]) || !trim(&r[CX]) || !trim(&r[MX])) return 0;
    struct a730_tables t = {0};
    static const unsigned mhz[] = {0,220,285,324,364,439,515,580,645,710,765,815,862,900};
    static const unsigned level[] = {0,48,56,64,80,96,128,144,192,224,256,320,384,416};
    t.perf[0] = 14; t.perf[1] = 3;
    for (unsigned i = 0; i < 14; i++) {
        if (!arc(&r[GFX], &r[MX], level[i], &t.perf[2 + 3*i])) return 0;
        // K60 DT supplies acd-level, no cx-level. KGSL adreno.c:1090-1096,
        // adreno_rpmh.c:225-235. Do not use a different phone's CX table.
        t.perf[3 + 3*i] = UINT32_MAX;
        t.perf[4 + 3*i] = mhz[i] * 1000;
    }
    // No qcom,gmu-freq-table. kgsl_gmu_core.c:1169-1170,1244-1249.
    static const unsigned gmu[] = {0, 64, 128};
    for (unsigned i = 0; i < 3; i++)
        if (!arc(&r[CX], &r[MX], gmu[i], &t.perf[50 + 2*i])) return 0;
    t.perf[53] = 200000; t.perf[55] = 500000;
    if (!bandwidth(r, t.bw)) return 0;
    *out = t;
    return 1;
}
