// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdint.h>
#define GT_ABI 0x99160001u
#define GT_READ 0x226444u /* FILE_DEVICE_UNKNOWN, read only, METHOD_BUFFERED */
#define GT_HWID L"ACPI\\K60T9916"
#define GT_GUID {0x662e994c,0x5b64,0x4128,{0xa3,0x2c,0xbb,0xd3,0x16,0x09,0x60,0x11}}
#define GT_N 10u
#define GT_X 14400u
#define GT_Y 32000u
enum gt_state { GT_OFF, GT_MAP, GT_RAIL, GT_PINS, GT_VERSION, GT_INFO, GT_RAW,
                GT_COORD, GT_READY, GT_BAD, GT_RESET };
struct gt_xy { uint16_t x,y; };
struct gt_frame {
    uint32_t abi, state, seq, mask, errors, supply;
    struct gt_xy pt[GT_N];
};
_Static_assert(sizeof(struct gt_frame)==64,"touch protocol");

static inline int panel_turn(int w,int h,unsigned orientation,int saved)
{
    if ((unsigned)saved<=3) return saved;
    // Route A: the physical top left is GT_X,GT_Y in portrait.
    return w>h ? (orientation==3 ? 3 : 1) : (orientation==2 ? 0 : 2);
}
static inline struct gt_xy gt_rotate(struct gt_xy pt,unsigned turn)
{
    unsigned x=((uint32_t)pt.x*65535+GT_X/2)/GT_X;
    unsigned y=((uint32_t)pt.y*65535+GT_Y/2)/GT_Y;
    if (turn&2) {x=65535-x; y=65535-y;}
    if (turn&1) return (struct gt_xy){(uint16_t)(65535-y),(uint16_t)x};
    return (struct gt_xy){(uint16_t)x,(uint16_t)y};
}
static inline int gt_corner(struct gt_xy pt)
{
    for (unsigned i=0;i<4;i++) {
        struct gt_xy s=gt_rotate(pt,i);
        if (s.x<19000 && s.y<19000) return (int)i;
    }
    return -1;
}
