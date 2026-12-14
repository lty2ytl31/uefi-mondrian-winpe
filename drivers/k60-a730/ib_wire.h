// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdint.h>
// Buffered request and response. The command stream contains no addresses.
// The CP sees only a validated private copy with kernel-generated relocations.
#define K60_IB_IOCTL 0x22e0c8u /* UNKNOWN, function 0x832, read + write */
#define K60_IB_ABI 0x73040001u
#define K60_MAX_DRAWS 48u
#define K60_MAX_SIDE 128u
#define K60_IB_DWORDS (10u+16u*K60_MAX_DRAWS)
struct k60_fill { uint32_t x,y,w,h,rgba; };
struct k60_ib {
    uint32_t abi,width,height,words;
    uint32_t pm4[K60_IB_DWORDS];
};
struct k60_pixels {
    uint32_t abi,width,height,fence;
    uint32_t rgba[K60_MAX_SIDE*K60_MAX_SIDE];
};
