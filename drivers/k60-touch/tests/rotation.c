// SPDX-License-Identifier: GPL-2.0-only
// Standalone ARM64 test entry point. No imports or physical controller.
#include "../touch.h"

__declspec(dllexport) unsigned rotation_test(void)
{
    const struct gt_xy raw[]={{0,0},{GT_X,0},{0,GT_Y},{GT_X,GT_Y},{GT_X/4,GT_Y/5}};
    const unsigned corner[4][4]={{3,2,1,0},{1,3,0,2},{0,1,2,3},{2,0,3,1}};
    const struct gt_xy off[]={{49151,52428},{52428,16384},{16384,13107},{13107,49151}};
    for (unsigned o=0;o<4;o++) {
        int w=o%2?3200:1440,h=o%2?1440:3200;
        int turn=panel_turn(w,h,o,9);
        for (unsigned i=0;i<4;i++) {
            struct gt_xy v=gt_rotate(raw[i],turn);
            if (v.x!=(corner[o][i]&1)*65535u || v.y!=(corner[o][i]>>1)*65535u)
                return 1+4*o+i;
            if (panel_turn(w,h,o,i)!=(int)i) return 21+4*o+i;
        }
        struct gt_xy v=gt_rotate(raw[4],turn);
        if (v.x!=off[o].x || v.y!=off[o].y) return 17+o;
    }
    return panel_turn(3200,1440,0,-1)==1 ? 0 : 37;
}
