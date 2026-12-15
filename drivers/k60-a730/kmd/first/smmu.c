// SPDX-License-Identifier: GPL-2.0-only
// K60 DT 3e34760 mondrian.dts:17282-17301,17766-17804 (skip-init).
// UniXNU-mondrian 76552b8 PongAdrenoPlatform.cpp:196-294, PongAdrenoCp.cpp:274-340.
// Do not reset this SMMU or change any foreign, masked, live or secure route.
#include "smmu.h"

static int descriptor(void *cookie, uint64_t pa, uint64_t *v)
{
    const struct k60_domain *d = cookie;
    uint64_t offset = pa - d->config.table_physical;
    if ((offset & 7) || offset >= K60_TABLE_PAGES * 4096) return 1;
    *v = ((volatile uint64_t *)d->table)[offset / 8];
    return 0;
}

static int in_range(uint64_t p,uint64_t n)
{
    return n && n<=(1ULL<<36) && p && !((p|n)&4095) && p<=(1ULL<<36)-n;
}
static int outside(const struct a730_lease *l,uint64_t p,uint64_t n)
{
    for (unsigned i=0;i<2;++i) {
        const struct a730_span *r=&l->reserved[i];
        if (!in_range(r->start,r->size) || (p<r->start+r->size && p+n>r->start)) return 0;
    }
    return 1;
}
// For new BOs also exclude all resident firmware, metadata and page tables.
int k60_dma_valid(const struct a730_lease *l,uint64_t p,uint64_t n)
{
    if (!in_range(p,n) || !outside(l,p,n)) return 0;
    for (unsigned i=0;i<NBUF+3;i++) {
        uint64_t pa=i<NBUF ? l->data_pa[i] : i<NBUF+2 ? l->table_pa[i-NBUF] : l->metadata_pa;
        uint64_t size=i<NBUF ? a730_layout[i].size : i<NBUF+2 ? K60_TABLE_PAGES*4096 : 4096;
        if (p<pa+size && p+n>pa) return 0;
    }
    return 1;
}

int k60_validate_lease(const struct a730_lease *l)
{
    if (!l || l->reserved[0].size!=A730_DB_BYTES || !l->gmu_bank || l->gmu_bank >= 21 ||
        (l->smccc_width != 32 && l->smccc_width != 64) ||
        (l->smccc_width == 32 && l->metadata_pa > 0xfffff000ULL)) return 0;
    for (unsigned i = 0; i < 6; i++) {
        if (l->slots[i] >= 24) return 0;
        for (unsigned j = 0; j < i; j++) if (l->slots[i] == l->slots[j]) return 0;
    }
    // The metadata page stays CPU/PAS-only. The board command DB and ZAP
    // reservation are never valid backing for a page table or client mapping.
    uint64_t begin[NBUF+3], end[NBUF+3];
    for (unsigned i = 0; i < NBUF+3; i++) {
        uint64_t n = i < NBUF ? a730_layout[i].size :
                     i < NBUF+2 ? K60_TABLE_PAGES * 4096 : 4096;
        begin[i] = i < NBUF ? l->data_pa[i] :
                   i < NBUF+2 ? l->table_pa[i-NBUF] : l->metadata_pa;
        if (!begin[i] || (begin[i] & 4095) || begin[i] > (1ULL<<36)-n) return 0;
        end[i] = begin[i] + n;
        if (!outside(l,begin[i],n)) return 0;
        if (l->reserved[0].start<l->reserved[1].start+l->reserved[1].size &&
            l->reserved[1].start<l->reserved[0].start+l->reserved[0].size) return 0;
        for (unsigned j = 0; j < i; j++)
            if (begin[i] < end[j] && begin[j] < end[i]) return 0;
    }
    return l->tables[0] && l->tables[1] &&
        !(((uintptr_t)l->tables[0] | (uintptr_t)l->tables[1]) & 4095) &&
        l->tables[0] != l->tables[1];
}

static int tables(struct k60_smmu *s, struct k60_domain *d, const struct a730_lease *l,
                  unsigned domain, uint32_t id0, uint32_t id2)
{
    unsigned n = 0;
    d->table = l->tables[domain];
    d->config = (ArmSmmu4KConfig){32,36,l->table_pa[domain],8192};
    for (unsigned j = 0; j < NBUF; j++) {
        const struct a730_layout *m = &a730_layout[j];
        if ((unsigned)m->domain != domain) continue;
        if (n >= 5) return 0;
        d->ranges[n++] = (ArmSmmu4KRange){m->va,l->data_pa[j],m->size,m->access,0,2};
    }
    s->last = ArmSmmu4KBuild(&d->config,d->ranges,n,d->table,K60_TABLE_PAGES,&d->built);
    if (s->last) return 0;
    d->ctx = (ArmSmmu4KContextConfig){
        .lower=&d->config,.lower_tables=&d->built,.id0=id0,.id2=id2,.asid=domain+1,
        .continue_after_fault=1,.polled_faults=1,.ignore_top_byte=1,.shared_asid=1
    };
    d->region = (ArmSmmu4KAuditRegion){d->ranges,n,K60_TABLE_PAGES,
        K60_TABLE_PAGES*512,d->seen,sizeof(d->seen)};
    d->audit = (ArmSmmu4KAuditConfig){{d,descriptor},&d->region,NULL};
    __asm__ volatile("dsb sy" ::: "memory");
    s->last = ArmSmmu4KAuditDeclaredContext(&d->ctx,&d->audit,&s->walk);
    return s->last == ArmSmmu4KSuccess;
}

// Preserve the first failure until the owner has drained and reset both
// masters. Never acknowledge a fault on behalf of another SMMU client.
static int poison(struct k60_smmu *s, uint32_t at, uint32_t value)
{
    if (!s->poisoned) {
        s->fault_reg=at;
        s->fault_value=value;
        s->poisoned=1;
    }
    s->active=0;
    return 0;
}

static int guard_faults(struct k60_smmu *s)
{
    ArmSmmu4KIo *io=&s->io;
    const uint32_t offsets[]={0,0x20,0x48,s->dom[0].at+0x58,s->dom[1].at+0x58};
    if (s->poisoned) return 0;
    for (unsigned i=s->pinned_irq?0:2;i<5;i++) {
        uint32_t v;
        if (io->read32(io->cookie,offsets[i],&v))
            return poison(s,offsets[i],UINT32_MAX);
        if (i==0 ? v!=0x002b0406 : i==1 ? v!=0x4c017e18 :
            i==2 ? v!=0 : (v&0xc00001fe)!=0)
            return poison(s,offsets[i],v);
    }
    return 1;
}

static int preflight(struct k60_smmu *s, const struct a730_lease *l, int diagnostic)
{
    if (!s || s->attempted || !k60_validate_lease(l)) return 0;
    s->attempted = 1;
    s->stage = 1;
    ArmSmmu4KIo *io = &s->io;
    uint32_t id0,id1,id2,v;
    void *c = io->cookie;
    if (!io->polled_faults || io->register_bytes != 0x40000 || !io->read32 || !io->write32 ||
        !io->read64 || !io->write64 || !io->barrier ||
        io->read32(c,0x20,&id0) || io->read32(c,0x24,&id1) || io->read32(c,0x28,&id2) ||
        (id1>>31) || (id1&255) <= l->gmu_bank || (id0&255) < 6) return 0;
    uint32_t pages = 1u << (((id1>>28)&7)+1);
    if (pages > 32 || pages < (id1&255)) return 0;
    s->stage = 2;
    // The platform must have leased ASIDs 1 and 2, before either bank is enabled.
    for (unsigned b = 0; b < (id1&255); b++) {
        uint32_t off = (pages+b)*4096;
        if (io->read32(c,off,&v)) return 0;
        if (!(v&1)) continue;
        if (b == 0 || b == l->gmu_bank) return 0;
        uint64_t lo,hi;
        if (io->read64(c,off+0x20,&lo) || io->read64(c,off+0x28,&hi)) return 0;
        if ((lo>>48)==1 || (lo>>48)==2 || (hi>>48)==1 || (hi>>48)==2) return 0;
    }
    // ArmSmmu4KStreams.c:13-25. For observation only, match the
    // firmware GFIE setting. The library rechecks it for each domain.
    // Global reporting belongs to firmware. Both private banks stay polled.
    if (!diagnostic && s->irq_owned) {
        if (io->read32(c,0,&v)) return 0;
        if (v&4u) {
            if (v!=0x002b0406 || id0!=0x4c017e18) return 0;
            s->pinned_irq=1;
            io->polled_faults=0;
        }
    }
    ArmSmmu4KIo scan=*io;
    if (diagnostic) {
        s->stage=3;
        if (io->read32(c,0,&v)) { s->last=ArmSmmu4KIoError; return 0; }
        scan.polled_faults=(v&4u)==0;
    }
    // Check both banks, all six SIDs, and both sets of tables before any I/O write.
    static const uint16_t sid[] = {5,0x405,0,0x400,1,0x401};
    for (unsigned i = 0; i < 2; i++) {
        struct k60_domain *d = &s->dom[i];
        d->bank = i == GMU_DOMAIN ? l->gmu_bank : 0;
        d->at = (pages+d->bank)*4096;
        d->count = i == GMU_DOMAIN ? 2 : 4;
        for (unsigned j = 0; j < d->count; j++) {
            unsigned index = i*2 + j;
            d->ids[j] = (ArmSmmu4KStream){l->slots[index],sid[index]};
        }
        s->stage = 3+3*i;
        s->last = ArmSmmu4KCheckFaultedStreams(&scan,d->ids,d->count,d->bank,&s->stream);
        if (s->last) return 0;
        s->stage++;
        if (io->read32(c,d->at+0x58,&v) || (v&0xc00001fe)) return 0;
        s->stage++;
        if (!tables(s,d,l,i,id0,id2)) return 0;
    }
    s->stage = 9;
    return 1;
}

int k60_smmu_preflight(struct k60_smmu *s, const struct a730_lease *l)
{
    return preflight(s,l,1);
}

int k60_smmu_begin(struct k60_smmu *s, const struct a730_lease *l)
{
    if (!preflight(s,l,0)) return 0;
    ArmSmmu4KIo *io = &s->io;
    void *c = io->cookie;
    uint32_t v;
    for (unsigned i = 0; i < 2; i++) {
        struct k60_domain *d = &s->dom[i];
        if (!guard_faults(s) || io->read32(c,d->at,&v) || (v&1)) return 0;
        // Only GPU CB0 uses the V500 ACTLR setting. No global configuration writes.
        if (i == GPU_DOMAIN && (io->write32(c,d->at+4,0x32b) || io->barrier(c) ||
            io->read32(c,d->at+4,&v) || v != 0x32b)) return 0;
        s->last = ArmSmmu4KProgramDisabledContext(io,d->bank,&d->ctx,4096,&s->program);
        if (s->last) return 0;
        if (!guard_faults(s)) return 0;
        s->last = ArmSmmu4KAttachStreams(io,&d->routes,d->ids,d->count,d->bank,&d->ctx,&s->stream);
        if (s->last) return 0;
    }
    s->active = 1;
    return k60_smmu_observe(s,1);
}

int k60_smmu_observe(struct k60_smmu *s, int audit)
{
    if (!s || !s->active || !guard_faults(s)) return 0;
    for (unsigned i = 0; i < 2; i++) {
        struct k60_domain *d = i==GPU_DOMAIN && s->job ? s->job : &s->dom[i];
        s->last = audit ?
            ArmSmmu4KObserveStreams(&s->io,&d->routes,&d->ctx,&s->stream) :
            ArmSmmu4KObserveOwnedStreams(&s->io,&d->routes,&d->ctx,&s->stream);
        if (s->last) return poison(s,0x800+i,s->last);
        if (audit) {
            s->last = ArmSmmu4KObserveAuditedContext(&s->io,d->bank,&d->ctx,&d->audit,&s->walk);
            if (s->last) return poison(s,d->at,s->last);
        }
    }
    return guard_faults(s);
}

// Keep the GMU and bootstrap mappings intact. A private translation root
// is built while invisible. Only an idle, exclusively leased GPU can bind it.
int k60_context_build(struct k60_smmu *s,struct k60_domain *d,uint64_t *table,
                      uint64_t pa,const ArmSmmu4KRange *bo,unsigned n)
{
    struct k60_domain *base=&s->dom[GPU_DOMAIN];
    if (!s->active || s->job || !table || !n || n>4 || d==base ||
        !in_range(pa,K60_TABLE_PAGES*4096) || ((uintptr_t)table&4095)) return 0;
    d->table=table;
    d->bank=base->bank;
    d->at=base->at;
    d->routes=base->routes;
    d->config=base->config;
    d->config.table_physical=pa;
    for (unsigned i=0;i<5;i++) d->ranges[i]=base->ranges[i];
    for (unsigned i=0;i<n;i++) d->ranges[5+i]=bo[i];
    s->last=ArmSmmu4KBuild(&d->config,d->ranges,n+5,table,K60_TABLE_PAGES,&d->built);
    if (s->last) return 0;
    d->ctx=base->ctx;
    d->ctx.lower=&d->config;
    d->ctx.lower_tables=&d->built;
    d->region=(ArmSmmu4KAuditRegion){d->ranges,n+5,K60_TABLE_PAGES,
        K60_TABLE_PAGES*512,d->seen,sizeof(d->seen)};
    d->audit=(ArmSmmu4KAuditConfig){{d,descriptor},&d->region,NULL};
    __asm__ volatile("dsb sy" ::: "memory");
    return !ArmSmmu4KAuditDeclaredContext(&d->ctx,&d->audit,&s->walk);
}

// Same ASID, same root geometry, serialized on the power-managed queue.
// On uncertain writes the caller quarantines BOTH roots until board reset.
int k60_context_swap(struct k60_smmu *s,struct k60_domain *from,struct k60_domain *to)
{
    struct k60_domain *boot=&s->dom[GPU_DOMAIN];
    ArmSmmu4KContextImage image;
    if ((s->job?s->job:boot)!=from || (from==boot)==(to==boot) ||
        !k60_smmu_observe(s,1) || to->bank!=from->bank || to->at!=from->at ||
        to->ctx.asid!=from->ctx.asid || ArmSmmu4KEncodeContext(&to->ctx,&image) ||
        ArmSmmu4KAuditDeclaredContext(&to->ctx,&to->audit,&s->walk)) return 0;
    ArmSmmu4KIo *io=&s->io;
    if (io->barrier(io->cookie) || io->write64(io->cookie,to->at+0x20,image.ttbr0) ||
        io->barrier(io->cookie) ||
        ArmSmmu4KSynchronizeOwnedContext(io,to->bank,&to->ctx,4096,&s->program))
        return poison(s,to->at+0x20,UINT32_MAX);
    s->job=to==boot?NULL:to;
    return k60_smmu_observe(s,1);
}
