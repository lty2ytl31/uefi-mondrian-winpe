// SPDX-License-Identifier: GPL-2.0-only
// WDK 10.0.28000.0 dispmprt.h:1850-1861,1907-1914. SharkyWoA Adreno740-KMD
// 81469ff ddi.c:247-279 and hw.c:2917-2959 inspire the adapter lifetime.
// Map only translated GPU resources. The KMDF entry runs after a separate
// exact resource check and never fabricates a Dxgkrnl handle or vtable.
#include "windows.h"
#include "power_table.h"

enum { CORE_REG, GMU_REG, RSCC_REG, PDC_REG, SMMU_REG, WINDOWS };
static const struct a730_span spaces[WINDOWS] = {
    {0x03d00000,0x40000}, {0x03d68000,0x37000}, {0x03d50000,0x10000},
    {0x0b290000,0x10000}, {0x03da0000,0x40000}
};
// GpuResources.asl. The AO and CX debug reservations are required but
// unused. The Gen7 GMU register offsets accessed here lie inside GMU_REG.
int A730ExactResources(const struct a730_span *mem,unsigned count)
{
    static const struct a730_span other[] = {{0x03d40000,0x10000},{0x03d61000,0x800}};
    if (!mem || count != WINDOWS + RTL_NUMBER_OF(other)) return 0;
    for (unsigned j=0;j<count;j++) {
        const struct a730_span *s = j < WINDOWS ? &spaces[j] : &other[j-WINDOWS];
        unsigned hits = 0;
        for (unsigned i=0;i<count;i++)
            hits += s->start == mem[i].start && s->size == mem[i].size;
        if (hits != 1) return 0;
    }
    return 1;
}
static int exclusive(void *cookie);
static int gcc_offset(uint32_t at)
{
    return at == 0x62000 || at == 0x81004 || at == 0x81010 || at == 0x81018;
}
static volatile ULONG *location(struct a730_windows *w, enum a730_window area, uint32_t off)
{
    unsigned n;
    if (area == ADRENO) {
        n = CORE_REG;
        if (off >= 0x68000) { n = GMU_REG; off -= 0x68000; }
    } else if (area == RSC_CTRL) n = RSCC_REG;
    else if (area == PDC_CTRL) n = PDC_REG;
    else return NULL;
    if (!w->map[n] || (off & 3) || off > spaces[n].size-4) return NULL;
    return (volatile ULONG *)((UCHAR *)w->map[n]+off);
}
static int read_word(void *cookie, enum a730_window area, uint32_t off, uint32_t *v)
{
    struct a730_windows *w = cookie;
    if (!exclusive(w)) return 0;
    if (area == GCC_CTRL) return gcc_offset(off) && w->board->gcc_read(w->board->cookie,off,v);
    volatile ULONG *addr = location(w,area,off);
    if (!addr) return 0;
    *v = READ_REGISTER_ULONG(addr);
    return 1;
}
static int write_word(void *cookie, enum a730_window area, uint32_t off, uint32_t value)
{
    struct a730_windows *w = cookie;
    if (!exclusive(w)) return 0;
    if (area == GCC_CTRL) return gcc_offset(off) && w->board->gcc_write(w->board->cookie,off,value);
    volatile ULONG *addr = location(w,area,off);
    if (!addr) return 0;
    WRITE_REGISTER_ULONG(addr,value);
    return 1;
}

// QSMMU V500 callbacks (zero success). Never expose an address to an escape.
static int read_s(void *cookie, size_t at, uint32_t *v)
{
    struct a730_windows *w = cookie;
    if (!exclusive(w) || (at & 3) || at > 0x3fffc) return 1;
    *v = READ_REGISTER_ULONG((volatile ULONG *)((UCHAR *)w->map[SMMU_REG]+at));
    return 0;
}
static int read64_s(void *cookie, size_t at, uint64_t *v)
{
    struct a730_windows *w = cookie;
    if (!exclusive(w) || (at & 7) || at > 0x3fff8) return 1;
    *v = READ_REGISTER_ULONG64((volatile ULONG64 *)((UCHAR *)w->map[SMMU_REG]+at));
    return 0;
}
static int write_s(void *cookie, size_t at, uint32_t value)
{
    struct a730_windows *w = cookie;
    if (!exclusive(w) || (at & 3) || at < 0x800 || at > 0x3fffc) return 1;
    WRITE_REGISTER_ULONG((volatile ULONG *)((UCHAR *)w->map[SMMU_REG]+at),value);
    return 0;
}
static int write64_s(void *cookie, size_t at, uint64_t value)
{
    struct a730_windows *w = cookie;
    if (!exclusive(w) || (at & 7) || at < 0x2000 || at > 0x3fff8) return 1;
    WRITE_REGISTER_ULONG64((volatile ULONG64 *)((UCHAR *)w->map[SMMU_REG]+at),value);
    return 0;
}
static int barrier_s(void *cookie)
{
    (void)cookie;
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}
static int time_us(void *cookie, uint64_t *value)
{
    (void)cookie;
    ULONG64 counter;
    *value = KeQueryInterruptTimePrecise(&counter) / 10;
    return 1;
}
static int delay_us(void *cookie, uint32_t us)
{
    (void)cookie;
    if (us <= 50) {
        KeStallExecutionProcessor(us);
        return 1;
    }
    LARGE_INTEGER t;
    t.QuadPart = -(LONGLONG)us * 10;
    return KeDelayExecutionThread(KernelMode,FALSE,&t) == STATUS_SUCCESS;
}
static int exclusive(void *cookie)
{
    struct a730_windows *w = cookie;
    return w->board->exclusive(w->board->cookie);
}
static int powered(void *cookie)
{
    struct a730_windows *w = cookie;
    if (!exclusive(w)) return 0;
    // The legacy Dxgkrnl entry receives already-owned clocks directly.
    if (w->power.step==RAIL_NEW) return 1;
    if (w->power.step!=RAIL_READY || w->power.fault) return 0;
    if (k60_supply_live(&w->parent)) return 1;
    w->power.fault=RAIL_PARENT;
    return 0;
}
// Stream validation requires non-null write callbacks. Never hand the
// diagnostic path an MMIO writer, even if its shared checks change later.
static int deny32(void *c,size_t at,uint32_t v)
{ (void)c; (void)at; (void)v; return 1; }
static int deny64(void *c,size_t at,uint64_t v)
{ (void)c; (void)at; (void)v; return 1; }
static int deny_attach(void *cookie, const struct a730_memory *mem)
{
    struct a730_windows *w=cookie;
    if (!powered(w) || mem!=&w->mem) return 0;
    w->mmu.io=(ArmSmmu4KIo){w,0x40000,read_s,read64_s,deny32,deny64,barrier_s,1};
    int ok=k60_smmu_preflight(&w->mmu,&w->lease);
    // W4 is a software checkpoint, never a physical address or TTBR.
    w->attempt.window=4;
    w->attempt.reg=w->mmu.stage;
    w->attempt.observed=ok ? 0 : (w->mmu.last ? (uint32_t)w->mmu.last : UINT32_MAX);
    return 0; // P3/E6 is mandatory until a proven DMA drain is available.
}
static int attach(void *cookie, const struct a730_memory *mem)
{
    struct a730_windows *w = cookie;
    if (!powered(w) || mem != &w->mem) return 0;
    w->mmu.io = (ArmSmmu4KIo){w,0x40000,read_s,read64_s,write_s,write64_s,barrier_s,1};
    // Only a full KMDF owner guarantees IRQ exclusion and reset/drain.
    w->mmu.irq_owned = w->parent.live != NULL;
    return k60_smmu_begin(&w->mmu,&w->lease);
}
static int check(void *cookie)
{
    struct a730_windows *w = cookie;
    // Revalidate translations after the scratch DMA and again before
    // publishing any pixels. Keep the in-flight polling path bounded.
    const struct a730_attempt *a=&w->attempt;
    int audit=(a->phase==OFFSCREEN && a->wptr==23) || a->phase==READBACK;
    return powered(w) && k60_smmu_observe(&w->mmu,audit);
}
static int authenticate(void *cookie, const struct a730_fw *fw)
{
    struct a730_windows *w = cookie;
    if (!powered(w) || !k60_smmu_observe(&w->mmu,1)) return 0;
    w->config.mdt = fw->metadata.p;
    w->config.mdt_bytes = fw->metadata.len;
    w->config.segment = fw->zap.p;
    w->config.segment_bytes = fw->zap.len;
    w->config.segment_file_index = 1;
    w->config.signature_file_index = 2;
    return PongAdrenoStartZap(&w->board->pas,&w->config,&w->auth,&w->zap) == PongZapSuccess &&
           w->auth.ready && !w->auth.poisoned && check(w);
}

static void *alloc_nc(size_t n, uint64_t *pa, unsigned bits)
{
    PHYSICAL_ADDRESS zero = {0}, high;
    high.QuadPart = (1LL<<bits) - 1;
    void *m = MmAllocateContiguousMemorySpecifyCache(n,zero,high,zero,MmNonCached);
    if (m) *pa = (uint64_t)MmGetPhysicalAddress(m).QuadPart;
    return m;
}
static void release_nc(void *p, size_t n)
{
    if (p) {
        // Private full-page, uncached allocations. Only aligned writes.
        volatile uint64_t *q = p;
        for (size_t i = 0; i < n/8; ++i) q[i] = 0;
        __asm__ volatile ("dsb sy" ::: "memory");
        MmFreeContiguousMemorySpecifyCache(p,n,MmNonCached);
    }
}
#include "ib.inc"
#ifdef A730_DISPLAY_QUEUE
#include "post.inc"
#endif
NTSTATUS A730FirstRelease(struct a730_windows *w)
{
    if (!w || !w->used || w->released) return STATUS_INVALID_DEVICE_STATE;
    if ((w->attempt.retain || w->power.writes) && !w->board->stopped(w->board->cookie))
        return STATUS_DEVICE_BUSY;
    for (unsigned i = WINDOWS; i-- > 0;) {
        if (!w->map[i]) continue;
        if (w->unmap) {
            NTSTATUS status = w->unmap(w->device,w->map[i]);
            if (!NT_SUCCESS(status)) return status;
        } else MmUnmapIoSpace(w->map[i],spaces[i].size);
        w->map[i] = NULL;
    }
    release_job(w);
    release_nc((void *)w->config.metadata.cpu,4096);
    for (unsigned i = 0; i < 2; i++) release_nc(w->lease.tables[i],K60_TABLE_PAGES*4096);
    for (unsigned i = 0; i < NBUF; i++) release_nc(w->mem.buf[i].cpu,w->mem.buf[i].bytes);
    w->released = 1;
    return STATUS_SUCCESS;
}
static NTSTATUS prepare(struct a730_windows *w, const DXGKRNL_INTERFACE *dx,
                        const struct a730_blob *images)
{
    for (unsigned i = 0; i < WINDOWS; i++) {
        PHYSICAL_ADDRESS translated;
        translated.QuadPart = spaces[i].start;
        PVOID v = NULL;
        if (dx) {
            NTSTATUS st = dx->DxgkCbMapMemory(dx->DeviceHandle,translated,(ULONG)spaces[i].size,
                                             FALSE,FALSE,MmNonCached,&v);
            if (!NT_SUCCESS(st)) return st;
        } else {
            v = MmMapIoSpaceEx(translated,spaces[i].size,PAGE_READWRITE | PAGE_NOCACHE);
        }
        if (!v) return STATUS_INVALID_ADDRESS;
        w->map[i] = v;
    }
    for (unsigned i = 0; i < NBUF; i++) {
        w->mem.buf[i].bytes = a730_layout[i].size;
        w->mem.buf[i].cpu = alloc_nc(a730_layout[i].size,&w->lease.data_pa[i],36);
        if (!w->mem.buf[i].cpu) return STATUS_INSUFFICIENT_RESOURCES;
    }
    for (unsigned i = 0; i < 2; i++) {
        w->lease.tables[i] = alloc_nc(K60_TABLE_PAGES*4096,&w->lease.table_pa[i],36);
        if (!w->lease.tables[i]) return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(w->lease.slots,w->board->slots,sizeof(w->lease.slots));
    w->lease.gmu_bank = w->board->gmu_bank;
    w->config.reserved = w->board->reserved;
    w->lease.reserved[0]=w->board->command_db;
    w->lease.reserved[1]=(struct a730_span){w->config.reserved.physical,w->config.reserved.bytes};
    w->lease.smccc_width = w->board->pas.smccc_width;
    w->config.metadata.cpu = alloc_nc(4096,&w->config.metadata.physical,
                                      w->lease.smccc_width == 32 ? 32 : 36);
    if (!w->config.metadata.cpu) return STATUS_INSUFFICIENT_RESOURCES;
    w->config.metadata.bytes = 4096;
    w->lease.metadata_pa = w->config.metadata.physical;
    if (!k60_validate_lease(&w->lease)) return STATUS_INVALID_ADDRESS;
    w->config.signature = images[B02].p;
    w->config.signature_bytes = images[B02].len;
    return STATUS_SUCCESS;
}
#include "read_power.inc"

static NTSTATUS start(struct a730_windows *w, const DXGKRNL_INTERFACE *dx,
    const struct k60_supply *supply,
    const struct a730_board *board, const struct a730_blob images[IMAGE_COUNT],
    uint32_t seq)
{
    if (!w || w->used || !images || !seq || seq == 0x07300302u || seq == ~0x07300302u ||
        (dx ? (!dx->DxgkCbMapMemory || !dx->DxgkCbUnmapMemory) :
              (!supply || !supply->oem7 || !supply->read || !supply->write)) ||
        !board || !board->exclusive || !board->stopped || !board->gcc_read || !board->gcc_write ||
        !board->pas.platform_ready || !board->pas.publish || !board->pas.scm ||
        (board->pas.smccc_width != 32 && board->pas.smccc_width != 64) ||
        !board->reserved.cpu || board->reserved.bytes != 0x2000 ||
        !board->reserved.physical || (board->reserved.physical&4095) ||
        board->reserved.physical > (1ULL<<36)-board->reserved.bytes ||
        (board->pas.smccc_width==32 && board->reserved.physical>(1ULL<<32)-board->reserved.bytes) ||
        ((uintptr_t)board->reserved.cpu & 4095)) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(w,sizeof(*w));
    w->used = 1;
    w->board = board;
    NTSTATUS st;
    if (dx) {
        w->device = dx->DeviceHandle;
        w->unmap = dx->DxgkCbUnmapMemory;
        st = A730Resources(dx,&w->missing);
        if (!NT_SUCCESS(st)) return st;
    }
    struct a730_fw fw;
    st = A730Firmware(images,&fw);
    if (!NT_SUCCESS(st)) return st;
    if (!exclusive(w) || board->pas.platform_ready(board->pas.cookie))
        return STATUS_DEVICE_NOT_READY;
    struct snapshot *snap = ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*snap),0x30333741);
    if (!snap) return STATUS_INSUFFICIENT_RESOURCES;
    st = read_power(snap);
    // D0 may have been delayed. An individually valid replacement is
    // not the firmware snapshot from which we prepared the HFI plan.
    if (NT_SUCCESS(st) && supply &&
        RtlCompareMemory(supply->oem7,snap->data.table,A730_OEM_BYTES)!=A730_OEM_BYTES)
        st = STATUS_DEVICE_CONFIGURATION_ERROR;
    if (NT_SUCCESS(st)) st = prepare(w,dx,images);
    if (NT_SUCCESS(st) && supply) {
        w->parent = (struct k60_access){board->cookie,board->exclusive,supply->read,
                                        supply->write,time_us,delay_us};
        enum k60_power_error rc = k60_power_on(&w->power,&w->parent,supply->limits,
                                                snap->db,sizeof(snap->db));
        if (rc != RAIL_OK)
            st = rc == RAIL_TIMEOUT ? STATUS_IO_TIMEOUT : STATUS_DEVICE_HARDWARE_ERROR;
    }
    if (NT_SUCCESS(st)) {
        const struct a730_io ops = {w,read_word,write_word,time_us,delay_us,
            powered,(supply && supply->probe_only) ? deny_attach : attach,check,authenticate};
        enum a730_failure rc = a730_run(&w->attempt,&ops,&w->mem,&fw,snap->db,sizeof(snap->db),seq);
        if (rc != PASS || w->attempt.phase != COMPLETE || !check(w) ||
            !k60_smmu_observe(&w->mmu,1)) {
            if (rc == PASS) {
                w->attempt.phase = READBACK;
                w->attempt.fault = HW_FAULT;
            }
            st = rc == TIMEOUT ? STATUS_IO_TIMEOUT : STATUS_DEVICE_HARDWARE_ERROR;
        }
    }
    ExFreePoolWithTag(snap,0x30333741);
    if (!w->attempt.retain && !w->power.writes) {
        NTSTATUS release = A730FirstRelease(w);
        if (!NT_SUCCESS(release)) return release;
    }
    return st;
}

NTSTATUS A730FirstStart(struct a730_windows *w, const DXGKRNL_INTERFACE *dx,
    const struct a730_board *board, const struct a730_blob images[IMAGE_COUNT], uint32_t seq)
{
    if (!dx) return STATUS_INVALID_PARAMETER;
    return start(w,dx,NULL,board,images,seq);
}

NTSTATUS A730ColdStart(struct a730_windows *w, const struct a730_board *board,
    const struct k60_supply *supply, const struct a730_blob images[IMAGE_COUNT], uint32_t seq)
{
    return start(w,NULL,supply,board,images,seq);
}
