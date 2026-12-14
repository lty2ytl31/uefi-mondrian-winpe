// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "frame.h"

// Fixed opaque scene shared by the Vulkan draw and the kernel's R2D test.
// Non-power-of-two dimensions, overlapping layers and asymmetric edges
// expose stale data, clipped writes, ordering, channel and stride mistakes.
struct k60_rect { uint8_t x,y,width,height,r,g,b; };
static const struct k60_rect k60_scene[] = {
    { 0, 0,24,24,  26, 21, 63},
    { 0, 4,24,10,  68, 44,112},
    { 0, 7,24, 7, 146, 65,133},
    { 0,10,24, 4, 245,117,104},
    { 3, 2, 1, 1, 182,202,255},
    {19, 4, 1, 1, 255,211,196},
    { 8, 4, 1, 1, 167,173,252},
    {12, 6, 5, 8, 255,214,135},
    {11, 7, 7, 7, 255,214,135},
    {10, 8, 9, 5, 255,214,135},
    { 0,13,24, 1, 255,169,104},
    { 0,14,24,10,  21, 64,106},
    { 0,14,24, 2,  59,135,155},
    { 0,16,24, 1,  38, 96,133},
    {10,14, 9, 1, 253,193,118},
    {12,15, 5, 1, 252,172,112},
    {11,16, 7, 1, 252,146,110},
    {13,18, 3, 1, 249,121,106},
    {12,20, 4, 1, 215,111,124},
    { 3,17, 5, 1,  46,148,168},
    {18,19, 5, 1,  55,120,159},
    { 0, 8, 2, 9,  31, 28, 69},
    { 2,10, 2, 6,  31, 28, 69},
    { 4,11, 2, 4,  31, 28, 69},
    { 6,13, 3, 2,  31, 28, 69},
    {20,12, 4, 3,  43, 36, 83},
    {22,10, 2, 3,  43, 36, 83},
    { 0,20, 3, 4,  16, 19, 46},
    { 3,22, 6, 2,  16, 19, 46},
    { 9,23,15, 1,  16, 19, 46},
    {19,22, 5, 1,  16, 19, 46},
    {22,21, 2, 1,  16, 19, 46}
};
enum { K60_RECTS = sizeof(k60_scene)/sizeof(k60_scene[0]) };

static inline uint32_t k60_expected(unsigned x,unsigned y)
{
    for (unsigned i=K60_RECTS;i;i--) {
        const struct k60_rect *r=&k60_scene[i-1];
        if (x-r->x<r->width && y-r->y<r->height)
            return 0xff000000u | (uint32_t)r->b<<16 | (uint32_t)r->g<<8 | r->r;
    }
    return 0;
}

static inline int k60_valid_frame(const struct k60_frame *f)
{
    if (!f || f->version!=K60_FRAME_VERSION || !f->generation ||
        f->fence!=k60_frame_fence(f->generation) || f->format!=K60_RGBA8 ||
        f->width!=K60_WIDTH || f->height!=K60_HEIGHT || f->rectangles!=K60_RECTS ||
        f->checksum!=k60_frame_hash(f->pixels)) return 0;
    for (unsigned i=0;i<K60_PIXELS;i++)
        if (f->pixels[i]!=k60_expected(i%K60_WIDTH,i/K60_WIDTH)) return 0;
    return 1;
}
