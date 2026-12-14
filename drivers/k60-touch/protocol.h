// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "touch.h"
struct gt_bus {
    void *ctx;
    int (*transfer)(void *,uint8_t *,unsigned);
    void (*wait)(void *,unsigned);
};
struct gt {
    struct gt_frame f;
    uint32_t cmd,report;
    uint8_t io[1032];
};
int gt_identify(struct gt *,const struct gt_bus *);
int gt_start(struct gt *,const struct gt_bus *);
int gt_sample(struct gt *,const struct gt_bus *);
int gt_decode(const uint8_t *,unsigned,struct gt_frame *);
uint32_t gt_rail(const uint8_t *,unsigned);
struct gt_rsc {
    void *ctx;
    uint32_t (*read)(void *,uint32_t);
    void (*write)(void *,uint32_t,uint32_t);
    void (*delay)(void *);
};
int gt_vote(const struct gt_rsc *,uint32_t);
