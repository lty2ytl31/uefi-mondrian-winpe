// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdint.h>

// A read-only snapshot of the D0 self-test, never a client submission buffer.
// Only packed RGBA bytes are exported. Padding and device addresses stay private.
#define K60_FRAME_IOCTL CTL_CODE(FILE_DEVICE_UNKNOWN,0x831,METHOD_BUFFERED,FILE_READ_ACCESS)
enum { K60_WIDTH = 24, K60_HEIGHT = 24, K60_PIXELS = K60_WIDTH*K60_HEIGHT,
       K60_RGBA8 = 37, K60_FRAME_VERSION = 1 };
struct k60_frame {
    uint32_t version, width, height, format;
    uint32_t generation, fence, rectangles, checksum;
    uint32_t pixels[K60_PIXELS];
};
_Static_assert(sizeof(struct k60_frame)==2336, "ARM64 frame format");

static inline uint32_t k60_frame_fence(uint32_t generation)
{
    return generation == UINT32_MAX ? 1 : generation+1;
}

static inline uint32_t k60_frame_hash(const uint32_t *pixels)
{
    uint32_t hash=2166136261u;
    for (unsigned i=0;i<K60_PIXELS;i++)
        for (unsigned b=0;b<32;b+=8)
            hash=(hash^((pixels[i]>>b)&255u))*16777619u;
    return hash;
}
