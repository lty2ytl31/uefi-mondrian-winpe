// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef K60_TRANSPORT_H
#define K60_TRANSPORT_H
#include <Library/K60UfsLayout.h>

// Legacy, single-doorbell UFSHCI. Slot zero is the sole outstanding DMA.
// The common buffer is allocated by the port or by EFI_PCI_IO_PROTOCOL.
// Data never references a buffer, descriptor or address supplied by an SRB.
#define H_CAP 0x00u
#define H_VER 0x08u
#define H_IS 0x20u
#define H_IE 0x24u
#define H_HCS 0x30u
#define H_HCE 0x34u
#define H_LIST 0x50u
#define H_DB 0x58u
#define H_CLEAR 0x5cu
#define H_RUN 0x60u
#define H_TASKS 0x70u
#define H_TASK_DB 0x78u
#define H_TASK_RUN 0x80u
#define H_COMPLETE 1u
#define H_ERRORS 0x00071880u  // Crypto, bus, host, UTP, device or link lost.
#define H_IRQ (H_COMPLETE | H_ERRORS)
#define H_CRYPTO 0x00040000u
#define H_DATA 4096u
#define H_MAX (128u * 1024u)
#define H_BYTES (H_DATA + H_MAX)
#define H_UCD 2048u
#define H_RESP 64u
#define H_PRD 576u
#define H_TIMEOUT 200000u

enum k60_result {
    H_OK, H_BUSY, H_FAULT, H_OCS, H_UPIU, H_CHECK, H_SHORT, H_DEADLINE,
    H_INVALID, H_OWNER
};

struct k60_hci {
    void *ctx;
    k60_u32 (*read)(void *, k60_u32);
    void (*write)(void *, k60_u32, k60_u32);
    void (*stall)(void *, k60_u32);
    void (*fence)(void *);
    volatile k60_byte *dma;
    k60_u64 bus;
    k60_u32 length;
    unsigned owned, failed, pending, writable, from_device;
    unsigned last_error, sense, asc, ascq;
    k60_byte tag, layout;
};

static inline k60_u32 h_read(struct k60_hci *h, k60_u32 offset)
{
    return h->read(h->ctx, offset);
}

static inline void h_write(struct k60_hci *h, k60_u32 offset, k60_u32 value)
{
    h->write(h->ctx, offset, value);
}

static inline void h_put(volatile k60_byte *p, k60_u32 v)
{
    p[0] = (k60_byte)v;
    p[1] = (k60_byte)(v >> 8);
    p[2] = (k60_byte)(v >> 16);
    p[3] = (k60_byte)(v >> 24);
}

static inline void h_put_be(volatile k60_byte *p, k60_u32 v)
{
    p[3] = (k60_byte)v;
    p[2] = (k60_byte)(v >> 8);
    p[1] = (k60_byte)(v >> 16);
    p[0] = (k60_byte)(v >> 24);
}
static inline void h_copy_to_dma(volatile k60_byte *dst, const k60_byte *src, k60_u32 bytes)
{
    volatile k60_u64 *d64 = (volatile k60_u64 *)dst;
    k60_u32 q = bytes >> 3;
    if ((((k60_u64)(unsigned long long)src) & 7u) == 0) {
        const k60_u64 *s64 = (const k60_u64 *)src;
        for (k60_u32 i = 0; i < q; i++) d64[i] = s64[i];
    } else {
        for (k60_u32 i = 0; i < q; i++) {
            const k60_byte *s = src + ((k60_u32)i << 3);
            d64[i] = (k60_u64)s[0] | ((k60_u64)s[1] << 8) |
                     ((k60_u64)s[2] << 16) | ((k60_u64)s[3] << 24) |
                     ((k60_u64)s[4] << 32) | ((k60_u64)s[5] << 40) |
                     ((k60_u64)s[6] << 48) | ((k60_u64)s[7] << 56);
        }
    }
    for (k60_u32 i = q << 3; i < bytes; i++) dst[i] = src[i];
}
static inline void h_copy_from_dma(k60_byte *dst, const volatile k60_byte *src, k60_u32 bytes)
{
    const volatile k60_u64 *s64 = (const volatile k60_u64 *)src;
    k60_u32 q = bytes >> 3;
    if ((((k60_u64)(unsigned long long)dst) & 7u) == 0) {
        k60_u64 *d64 = (k60_u64 *)dst;
        for (k60_u32 i = 0; i < q; i++) d64[i] = s64[i];
    } else {
        for (k60_u32 i = 0; i < q; i++) {
            k60_u64 v = s64[i];
            k60_byte *d = dst + ((k60_u32)i << 3);
            d[0] = (k60_byte)v;       d[1] = (k60_byte)(v >> 8);
            d[2] = (k60_byte)(v >> 16); d[3] = (k60_byte)(v >> 24);
            d[4] = (k60_byte)(v >> 32); d[5] = (k60_byte)(v >> 40);
            d[6] = (k60_byte)(v >> 48); d[7] = (k60_byte)(v >> 56);
        }
    }
    for (k60_u32 i = q << 3; i < bytes; i++) dst[i] = src[i];
}

static inline k60_u32 h_be(const volatile k60_byte *p)
{
    return ((k60_u32)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static inline int h_latch(struct k60_hci *h, int fault)
{
    h->failed = 1;
    h->writable = 0;
    h->last_error = (unsigned)fault;
    if (h->owned) h_write(h, H_IE, 0);
    return fault;
}

static inline int h_stop(struct k60_hci *h)
{
    h->writable = 0;
    if (!h->owned) return H_OK;
    h_write(h, H_IE, 0);
    if (h_read(h,H_LIST) != (k60_u32)h->bus ||
        h_read(h,H_LIST+4) != (k60_u32)(h->bus >> 32))
        return h_latch(h,H_OWNER);
    // UTRLCLR has inverted semantics: clear only our slot, and never
    // acknowledge a media write whose completion is no longer knowable.
    if (h->pending && h_read(h,H_DB) == 1 && !h_read(h,H_TASK_DB)) {
        h_write(h,H_CLEAR,~1u);
        h->fence(h->ctx);
        for (unsigned i=0; i<100 && (h_read(h,H_DB)&1); i++) h->stall(h->ctx,1);
    }
    if (h_read(h,H_DB) || h_read(h,H_TASK_DB)) return h_latch(h,H_BUSY);
    h_write(h,H_RUN,0);
    h->fence(h->ctx);
    if (h_read(h,H_RUN) & 1u) return h_latch(h,H_OWNER);
    h_write(h,H_LIST,0);
    h_write(h,H_LIST+4,0);
    h_write(h,H_IS,h_read(h,H_IS) & H_IRQ);
    h->fence(h->ctx);
    if (h_read(h,H_LIST) || h_read(h,H_LIST+4)) return h_latch(h,H_OWNER);
    h->owned = 0;
    h->pending = 0;
    return H_OK;
}

// Windows only adopts an awake HCE with both firmware DMA lists stopped.
// Cold DME link startup belongs exclusively to the PC test firmware.
static inline int h_claim(struct k60_hci *h, int model)
{
    k60_u32 cap = h_read(h,H_CAP), version = h_read(h,H_VER);
    if (h->owned || h->failed || h->pending || !h->dma || !h->bus ||
        (h->bus & 1023) || h->bus > ~(k60_u64)0 - H_BYTES ||
        (!(cap & 0x01000000u) && h->bus+H_BYTES > 0x100000000ULL) ||
        cap == 0xffffffffu || version != (model ? 0x410u : 0x300u) ||
        !(h_read(h,H_HCE) & 1) || (h_read(h,H_HCS) & 15) != 15 ||
        h_read(h,H_DB) || h_read(h,H_TASK_DB) || h_read(h,H_IE) ||
        (h_read(h,H_RUN) & 1) || (h_read(h,H_TASK_RUN) & 1) ||
        h_read(h,H_LIST) || h_read(h,H_LIST+4) ||
        h_read(h,H_TASKS) || h_read(h,H_TASKS+4) ||
        (h_read(h,H_IS) & H_ERRORS))
        return h_latch(h,H_OWNER);
    for (unsigned i = 0; i < H_DATA; i++) h->dma[i] = 0;
    h->fence(h->ctx);
    h_write(h,H_IS,H_COMPLETE);
    h_write(h,H_LIST,(k60_u32)h->bus);
    h_write(h,H_LIST+4,(k60_u32)(h->bus >> 32));
    h->owned = 1;
    if (h_read(h,H_LIST) != (k60_u32)h->bus ||
        h_read(h,H_LIST+4) != (k60_u32)(h->bus >> 32))
        return h_latch(h,H_OWNER);
    h_write(h,H_RUN,1);
    if (!(h_read(h,H_RUN) & 1)) return h_latch(h,H_OWNER);
    return H_OK;
}

// Generate a canonical UPIU. No user CDB, additional LUN, descriptor query,
// or other media-changing opcode is copied into the UFS command buffer.
static inline int h_start(struct k60_hci *h, unsigned op, k60_u32 lba,
                          k60_u32 blocks, int fua, const k60_byte *payload)
{
    volatile k60_byte *tr = h->dma;
    volatile k60_byte *up = tr + H_UCD;
    volatile k60_byte *prd = up + H_PRD;
    k60_u64 ucd = h->bus + H_UCD, data = h->bus + H_DATA;
    k60_u32 bytes = 0, dd = 0;
    if (h->pending || !h->owned || h->failed) return H_OWNER;
    if (op == 0x28 || op == 0x2a) {
        if (blocks == 0 || blocks > H_MAX / K60_BLOCK ||
            lba >= K60_LU_BLOCKS || blocks > K60_LU_BLOCKS-lba) return H_INVALID;
        if (op == 0x2a && (!payload || !h->writable)) return H_INVALID;
        if (h->writable) {
            k60_u32 physical;
            if (lba < K60_WINDOW || !k60_map(h->layout,lba-K60_WINDOW,blocks,
                                             op==0x2a,&physical) || lba!=physical)
                return H_INVALID;
        }
        dd = op == 0x28 ? 2 : 1;
        bytes = blocks*K60_BLOCK;
    } else if (lba || blocks) {
        return H_INVALID;
    } else if (op == 0x25) {
        dd = 2;
        bytes = 8;
    } else if (op != 0x00 && !(op == 0x35 && h->writable)) {
        return H_INVALID;
    }
    if (h_read(h,H_DB) || h_read(h,H_TASK_DB) ||
        h_read(h,H_LIST) != (k60_u32)h->bus ||
        h_read(h,H_LIST+4) != (k60_u32)(h->bus >> 32) ||
        !(h_read(h,H_RUN) & 1) || !(h_read(h,H_HCS) & 1) ||
        (h_read(h,H_IS) & H_ERRORS)) return h_latch(h,H_FAULT);
    h_write(h,H_IS,H_COMPLETE);
    for (unsigned i = 0; i < H_PRD + 16; i++) up[i] = 0;
    h_put(tr,0x11000000u | (dd << 25)); // Storage, interrupt, direction.
    h_put(tr+8,15);
    h_put(tr+16,(k60_u32)ucd);
    h_put(tr+20,(k60_u32)(ucd >> 32));
    h_put(tr+24,(H_RESP/4 << 16) | ((H_PRD-H_RESP)/4));
    h_put(tr+28,(H_PRD/4 << 16) | (bytes ? 1u : 0u));
    up[0] = 1;
    up[1] = (k60_byte)(1u | (dd << 5)); // ordered task
    up[3] = ++h->tag;
    h_put_be(up+12,bytes);
    up[16] = (k60_byte)op;
    if (blocks) {
        up[17] = fua ? 8 : 0;
        h_put_be(up+18,lba);
        up[23] = (k60_byte)(blocks >> 8);
        up[24] = (k60_byte)blocks;
    }
    if (bytes) {
        h_put(prd,(k60_u32)data);
        h_put(prd+4,(k60_u32)(data >> 32));
        h_put(prd+12,bytes-1);
    }
    if (dd == 1) {
        h_copy_to_dma(h->dma + H_DATA, payload, bytes);
    }
    h->pending = 1;
    h->from_device = dd == 2;
    h->length = bytes;
    h->sense = h->asc = h->ascq = 0;
    h->fence(h->ctx);
    h_write(h,H_DB,1);
    return H_OK;
}

static inline int h_finish(struct k60_hci *h, k60_byte *dest)
{
    if (!h->pending || !h->owned || h->failed) return H_OWNER;
    k60_u32 status = h_read(h,H_IS);
    if (status & H_ERRORS) return h_latch(h,H_FAULT);
    k60_u32 db = h_read(h,H_DB);
    if ((db & ~1u) || h_read(h,H_TASK_DB) ||
        h_read(h,H_LIST) != (k60_u32)h->bus ||
        h_read(h,H_LIST+4) != (k60_u32)(h->bus >> 32)) return h_latch(h,H_OWNER);
    if (db & 1) return H_BUSY;
    h->fence(h->ctx);
    const volatile k60_byte *rsp = h->dma + H_UCD + H_RESP;
    h_write(h,H_IS,H_COMPLETE);
    h->pending = 0;
    if (h_read(h,H_IS) & H_ERRORS) return h_latch(h,H_FAULT);
    if (h->dma[8] != 0) return h_latch(h,H_OCS);
    if (rsp[0] != 0x21 || rsp[2] || rsp[3] != h->tag)
        return h_latch(h,H_UPIU);
    if (rsp[6] || rsp[7]) {
        unsigned len = (rsp[32] << 8) | rsp[33];
        unsigned data = (rsp[10] << 8) | rsp[11];
        if (rsp[7] == 2 && len >= 14 && len+2 <= data && data <= H_PRD-H_RESP-32 &&
            (rsp[34] & 0x7e) == 0x70) {
            h->sense = rsp[36] & 15;
            h->asc = rsp[46];
            h->ascq = rsp[47];
        }
        return H_CHECK;
    }
    if ((rsp[1] & 0x60) || h_be(rsp+12)) return h_latch(h,H_SHORT);
    if (h->from_device) {
        if (!dest) return h_latch(h,H_INVALID);
        h_copy_from_dma(dest, h->dma + H_DATA, h->length);
    }
    return H_OK;
}

static inline int h_sync(struct k60_hci *h, unsigned op, k60_u32 lba,
                         k60_u32 count, k60_byte *out)
{
    int rc = h_start(h,op,lba,count,0,0);
    if (rc != H_OK) return rc;
    for (unsigned i = 0; i < H_TIMEOUT; i++) {
        rc = h_finish(h,out);
        if (rc != H_BUSY) return rc;
        h->stall(h->ctx,10);
    }
    return h_latch(h,H_DEADLINE);
}

static inline int h_probe_read(void *ctx, k60_u32 lba, k60_u32 count, k60_byte *data)
{
    return h_sync((struct k60_hci *)ctx,0x28,lba,count,data) == H_OK;
}

static inline int h_probe(struct k60_hci *h, k60_byte *scratch)
{
    k60_byte capacity[8];
    int rc = H_CHECK;
    for (unsigned i = 0; i < 4; i++) {
        rc = h_sync(h,0,0,0,0);
        if (rc == H_OK) rc = h_sync(h,0x25,0,0,capacity);
        if (rc == H_OK) break;
        if (rc != H_CHECK || (h->sense != 6 && h->sense != 2)) break;
        h->stall(h->ctx,1000);
    }
    if (rc != H_OK) return h_latch(h,rc);
    unsigned version;
    int error = k60_detect(h,h_probe_read,scratch,
                             (k60_u64)h_be(capacity)+1,h_be(capacity+4),&version);
    if (error || !k60_blocks(version)) return h_latch(h,0x100 + error);
    h->layout=(k60_byte)version;
    return H_OK;
}
#endif
