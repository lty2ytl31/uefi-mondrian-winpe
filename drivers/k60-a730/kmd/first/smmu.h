// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "first.h"
#include "ArmSmmu4KAudit.h"
#include "ArmSmmu4KStreams.h"

#define K60_TABLE_PAGES 16u
struct k60_domain {
    uint64_t *table;
    ArmSmmu4KConfig config;
    ArmSmmu4KRange ranges[9];
    ArmSmmu4KResult built;
    ArmSmmu4KContextConfig ctx;
    ArmSmmu4KAuditRegion region;
    ArmSmmu4KAuditConfig audit;
    uint8_t seen[K60_TABLE_PAGES];
    ArmSmmu4KStream ids[4];
    ArmSmmu4KStreamState routes;
    unsigned count, bank, at;
};
struct k60_smmu {
    struct k60_domain *job;
    struct k60_domain dom[2];
    ArmSmmu4KIo io;
    ArmSmmu4KAuditResult walk;
    ArmSmmu4KStreamResult stream;
    ArmSmmu4KProgramResult program;
    unsigned attempted, active, stage;
    unsigned irq_owned, pinned_irq, poisoned;
    uint32_t fault_reg, fault_value;
    ArmSmmu4KStatus last;
};
// All backing allocations are contiguous and exclusive. 'slots' comes from
// the owner of the stream table, never a search for apparently unused slots.
struct a730_lease {
    struct a730_span reserved[2];
    uint64_t data_pa[NBUF], table_pa[2], metadata_pa;
    uint64_t *tables[2];
    unsigned slots[6], gmu_bank, smccc_width;
};
int k60_validate_lease(const struct a730_lease *);
int k60_smmu_preflight(struct k60_smmu *, const struct a730_lease *);
int k60_smmu_begin(struct k60_smmu *, const struct a730_lease *);
int k60_smmu_observe(struct k60_smmu *, int audit);

int k60_dma_valid(const struct a730_lease *,uint64_t,uint64_t);
int k60_context_build(struct k60_smmu *,struct k60_domain *,uint64_t *,uint64_t,
                      const ArmSmmu4KRange *,unsigned);
int k60_context_swap(struct k60_smmu *,struct k60_domain *,struct k60_domain *);
