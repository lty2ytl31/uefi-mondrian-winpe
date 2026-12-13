// SPDX-License-Identifier: GPL-2.0-only
// Use the same parser in the optional firmware and WDK builds.
// K60 board-specific transport. No equivalent found in the SM8475 ports.
// Preserve just the seven validated AOP records, without other AOP data,
// pointers, or a Windows mapping of the firmware-owned 128 KiB reservation.
#include "power_table.h"
#include "rails.h"
#include "../power.c"

// KGSL's fastest GMU entry is 500 MHz. Its vote pairs the CX index with
// the matching MX index. Preserve existing clients without voting the
// maximum of every rail. The RPMh owner also authenticates both addresses.
int k60_plan_votes(const uint8_t *db, size_t n, const struct k60_limit *limits,
                   struct k60_vote *out)
{
    struct a730_tables t;
    struct resource_data r[COUNT];
    if (!out || !limits || !a730_power_tables(0x07030002,db,n,&t) ||
        !decode(db,r) || !trim(&r[MX]) || !trim(&r[CX])) return 0;
    const uint32_t gmuvote = t.perf[54];
    struct k60_vote pair[2];
    for (unsigned i = 0; i < K60_RAILS; ++i) {
        const struct resource_data *rail = &r[i == K60_MX ? MX : CX];
        const struct k60_limit *limit = &limits[i];
        unsigned index = (gmuvote >> (i == K60_MX ? 8 : 0)) & 255;
        if (index < limit->floor) index = limit->floor;
        if (!index || index > limit->ceiling || limit->ceiling >= 16 ||
            limit->ceiling >= rail->len/2 || rail->address != limit->address ||
            u16(rail->data + index*2) < (gmuvote >> 16)) return 0;
        pair[i] = (struct k60_vote){rail->address,index};
    }
    out[0] = pair[0];
    out[1] = pair[1];
    return 1;
}

enum { BODY = 48, RECORDS = 144, AUX = 144+24*7 };
static const uint8_t identity[36] = {
    'O','E','M','7', 0,8,0,0, 1,0, 'K','6','0',' ',' ',' ',
    'K','6','0','A','7','3','0',' ', 1,0,0,0, 'K','6','0',' ', 1,0,0,0
};
_Static_assert(BODY + AUX + 3*512 + 4*8 <= A730_OEM_BYTES, "power table bounds");
static void emit16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void emit32(uint8_t *p, uint32_t v)
{
    emit16(p,v);
    emit16(p+2,v >> 16);
}
static uint32_t payload_crc(const uint8_t *p)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = BODY; i < A730_OEM_BYTES; ++i) {
        crc ^= p[i];
        for (unsigned j = 0; j < 8; j++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return ~crc;
}
static uint8_t checksum(const uint8_t *p)
{
    uint8_t sum = 0;
    for (size_t i = 0; i < A730_OEM_BYTES; i++) sum += p[i];
    return (uint8_t)(0u - sum);
}
int a730_export_power(const uint8_t *db, size_t n, uint8_t *out, size_t cap)
{
    struct resource_data resources[COUNT];
    struct a730_tables check;
    if (!out || cap != A730_OEM_BYTES || !db || n != A730_DB_BYTES ||
        !a730_power_tables(0x07030002,db,n,&check) || !decode(db,resources)) return 0;
    for (unsigned i = 0; i < cap; i++) out[i] = i < sizeof(identity) ? identity[i] : 0;
    emit32(out+36,0x07030002);
    emit32(out+44,1);
    uint8_t *p = out+BODY;
    emit32(p,u32(db));
    emit32(p+4,0x0c0330db);
    for (unsigned j = 0; j < 2; ++j) {
        uint8_t *dir = p + 8 + j*16;
        emit16(dir,j ? 5 : 3);
        emit16(dir+2,j ? 72 : 0);
        emit16(dir+4,AUX-RECORDS);
        emit16(dir+6,j ? 4 : 3);
    }
    unsigned offset = 0;
    for (unsigned i = 0; i < COUNT; ++i) {
        uint8_t *record = p+RECORDS+i*24;
        const struct resource_data *r = &resources[i];
        if (r->len > (i < SH0 ? 512u : 8u) || r->len > cap-BODY-AUX-offset) return 0;
        for (unsigned j = 0; j < 8; j++) record[j] = names[i][j];
        emit32(record+16,r->address);
        emit16(record+20,r->len);
        emit16(record+22,offset);
        for (unsigned j = 0; j < r->len; j++) p[AUX+offset+j] = r->data[j];
        offset += r->len;
    }
    emit32(out+40,payload_crc(out));
    out[9] = checksum(out);
    return 1;
}
int a730_import_power(const uint8_t *table, size_t n, uint8_t *db, size_t cap)
{
    if (!table || !db || n != A730_OEM_BYTES || cap != A730_DB_BYTES) return 0;
    for (size_t i = 0; i < sizeof(identity); ++i)
        if (i != 9 && table[i] != identity[i]) return 0;
    if (checksum(table) || u32(table+36) != 0x07030002 || u32(table+44) != 1 ||
        u32(table+40) != payload_crc(table)) return 0;
    for (size_t i = 0; i < cap; ++i) db[i] = i < n-BODY ? table[BODY+i] : 0;
    // Reject reordered records, hidden data and pointers outside the payload
    // even if the ACPI checksum and CRC are correct. Neither is authentication.
    uint8_t regenerated[A730_OEM_BYTES];
    if (!a730_export_power(db,cap,regenerated,sizeof(regenerated))) return 0;
    for (size_t i = 0; i < n; i++) if (table[i] != regenerated[i]) return 0;
    return 1;
}
