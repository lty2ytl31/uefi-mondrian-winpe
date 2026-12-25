// SPDX-License-Identifier: BSD-2-Clause-Patent
// A single virtual direct access disk. No command is forwarded verbatim.
#ifndef K60_SCSI_H
#define K60_SCSI_H
#include "transport.h"

enum k60_kind { K_DATA, K_READ, K_WRITE, K_FLUSH, K_REJECT };
enum k60_dir { K_NONE, K_IN, K_OUT };
struct k60_command {
    unsigned kind, lba, count, fua, bytes;
    unsigned key, asc;
    k60_byte response[96];
};

static inline void k60_reject(struct k60_command *r, unsigned key, unsigned asc)
{
    r->kind = K_REJECT;
    r->key = key;
    r->asc = asc;
    r->bytes = 0;
}

static inline void k60_reply(struct k60_command *r, unsigned n, unsigned alloc,
                             unsigned bytes, unsigned direction)
{
    if ((bytes && direction != K_IN) || n > sizeof(r->response)) {
        k60_reject(r,5,0x24);
        return;
    }
    r->kind = K_DATA;
    r->bytes = n < alloc ? n : alloc;
    if (r->bytes > bytes) r->bytes = bytes;
}

static inline unsigned k60_be16(const k60_byte *p)
{
    return (p[0] << 8) | p[1];
}

static inline void k60_text(k60_byte *out, const char *s, unsigned n)
{
    while (n--) *out++ = (k60_byte)*s++;
}

static inline void k60_scsi(unsigned version, struct k60_command *r, const k60_byte *c,
                            unsigned length, unsigned bytes, unsigned direction)
{
    unsigned blocks = k60_blocks(version);
    k60_byte *d = r->response;
    for (unsigned i=0; i<sizeof(*r); i++) ((k60_byte *)r)[i] = 0;
    k60_reject(r,5,0x24);
    if (!length || length > 16 || !c) return;
    unsigned op = c[0], group = op >> 5;
    unsigned size = group == 0 ? 6 : group <= 2 ? 10 : group == 4 ? 16 :
                    group == 5 ? 12 : 0;
    if (!size || length != size) return;
    switch (op) {
    case 0x00: // TEST UNIT READY
    case 0x1b: // A virtual unit cannot eject, power down or change the link.
    case 0x1e:
        if (bytes || (op == 0x1b && (c[4] & 0xfe))) return;
        r->kind = K_DATA;
        return;
    case 0x03:
        d[0] = 0x70;
        d[7] = 10;
        k60_reply(r,18,c[4],bytes,direction);
        return;
    case 0x12: {
        unsigned n = 0;
        if (c[1] & 0xfe) return;
        if (!(c[1] & 1)) {
            if (c[2]) return;
            d[2] = 6; d[3] = 2; d[4] = 31;
            k60_text(d+8,"K60     userdata        0100",28);
            n = 36;
        } else {
            d[1] = c[2];
            switch (c[2]) {
            case 0:
                d[3] = 3; d[4] = 0; d[5] = 0x80; d[6] = 0x83; n = 7;
                break;
            case 0x80:
                d[3] = 16; k60_text(d+4,"K60-USERDATA-001",16); n = 20;
                break;
            case 0x83:
                d[3] = 28; d[4] = 2; d[5] = 1; d[7] = 24;
                k60_text(d+8,"K60     K60-USERDATA-001",24); n = 32;
                break;
            default:
                return;
            }
        }
        k60_reply(r,n,k60_be16(c+3),bytes,direction);
        return;
    }
    case 0xa0: // REPORT LUNS, one address, zero
        if (c[2] != 0 && c[2] != 2) return;
        d[3] = 8;
        k60_reply(r,16,h_be(c+6),bytes,direction);
        return;
    case 0x25: // READ CAPACITY(10)
        h_put_be(d,blocks-1);
        h_put_be(d+4,K60_BLOCK);
        k60_reply(r,8,8,bytes,direction);
        return;
    case 0x9e: // READ CAPACITY(16) only
        if (c[1] != 0x10) return;
        h_put_be(d+4,blocks-1);
        h_put_be(d+8,K60_BLOCK);
        k60_reply(r,32,h_be(c+10),bytes,direction);
        return;
    case 0x1a:
    case 0x5a: {
        unsigned head = op == 0x1a ? 4 : 8;
        unsigned page = c[2] & 63;
        if ((page != 0x3f && page != 8) || c[3] || (c[2] >> 6) == 3) return;
        d[head == 4 ? 0 : 1] = (k60_byte)(head+20-(head == 4 ? 1 : 2));
        d[head == 4 ? 2 : 3] = 0x10; // DPOFUA
        d[head] = 8; d[head+1] = 18;
        if ((c[2] >> 6) != 1) d[head+2] = 4; // WCE, SYNCHRONIZE CACHE required
        k60_reply(r,head+20,head == 4 ? c[4] : k60_be16(c+7),bytes,direction);
        return;
    }
    case 0x35:
    case 0x91:
        if (bytes || c[1]) return;
        r->kind = K_FLUSH;
        return;
    case 0x28: case 0x2a:
    case 0xa8: case 0xaa:
    case 0x88: case 0x8a: {
        int write = (op & 2) != 0;
        if (c[1] & ~0x18u) return; // only DPO and FUA
        k60_u64 start = h_be(c+2);
        if (length == 16) start = (start << 32) | h_be(c+6);
        unsigned count = length == 10 ? k60_be16(c+7) : h_be(c+length-6);
        if (!count && !bytes) {
            r->kind = K_DATA;
            return;
        }
        if (!count || count > H_MAX / K60_BLOCK || count*K60_BLOCK != bytes ||
            direction != (write ? K_OUT : K_IN)) return;
        if (!k60_map(version,start,count,write,&r->lba)) {
            if (write && start < blocks && count <= blocks-start)
                k60_reject(r,7,0x27);  // protected GPT or guard band
            else k60_reject(r,5,0x21);
            return;
        }
        r->kind = write ? K_WRITE : K_READ;
        r->bytes = bytes;
        r->count = count;
        r->fua = (c[1] >> 3) & 1;
        return;
    }
    default:
        k60_reject(r,5,0x20);
    }
}
#endif
