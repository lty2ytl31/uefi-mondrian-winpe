// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host test. No Windows headers, USB device access or subprocesses.
#include <assert.h>
#include <stdio.h>
#include "winpe-usb-guard.h"

static void topology(void)
{
    Bus b = { .roots = 1, .hubs = 1, .expected = 6 };
    observePort(&b, 1, 1, 1, 1, 0x05e3, 0x0610, 1);
    observePort(&b, 1, 2, 0, 0, 0, 0, 0);
    observePort(&b, 0, 1, 1, 0, 0x18f8, 0x1286, 1);
    observePort(&b, 0, 2, 0, 0, 0, 0, 0);
    observePort(&b, 0, 4, 0, 0, 0, 0, 0);
    assert(classify(&b) == INCOMPLETE); // port 3 unread
    Bus saved = b;
    observePort(&b, 0, 3, 1, 0, 0x0781, 0x5591, 1);
    assert(classify(&b) == STORAGE);
    b = saved;
    observePort(&b, 0, 3, 1, 0, 0x0781, 0x1234, 1);
    assert(classify(&b) == EXTRA);
    b = saved;
    observePort(&b, 0, 3, 0, 0, 0, 0, 0);
    assert(classify(&b) == MOUSE_ONLY);
    b.error = 1;
    assert(classify(&b) == INCOMPLETE);
    b = (Bus){ .roots = 1, .expected = 2 };
    observePort(&b, 1, 2, 0, 0, 0, 0, 0);
    saved = b;
    for (int status = 1; status <= 11; ++status) {
        b = saved;
        observePort(&b, 1, 1, status, 0, 0, 0, 0);
        assert(classify(&b) != EMPTY);
    }
    b = saved;
    observePort(&b, 1, 1, 0, 0, 0, 0, 0);
    assert(classify(&b) == EMPTY);
    ++b.hubs;
    assert(classify(&b) != EMPTY);
    ++b.roots;
    assert(classify(&b) == EXTRA);
}

static Trial armed(uint32_t start)
{
    Trial t = {0};
    for (int i = 0; i < 3; ++i)
        advance(&t, MOUSE_ONLY, 1, start - 1000 + 500*i, 7);
    assert(canConfirm(&t, start) && !canConfirm(&t, start + GAP_MS + 1));
    confirmTrial(&t, start);
    assert(t.phase == ARMED);
    return t;
}

static void testRun(uint32_t start)
{
    Trial t = armed(start);
    assert(advance(&t, MOUSE_ONLY, 1, start + 500, 5) == ARMED);
    for (int i = 2; i < 6; ++i)
        assert(advance(&t, INCOMPLETE, 1, start + i*500, 12) == SETTLING);
    for (int i = 6; i < 26; ++i)
        assert(advance(&t, EMPTY, 1, start + i*500, 10) == COUNTDOWN);
    assert(advance(&t, EMPTY, 1, start + 13000, 10) == CHECK_AGAIN);
    for (Topology view = INCOMPLETE; view < EMPTY; ++view) {
        Trial changed = t;
        assert(advance(&changed, view, 1, start + 13011, 10) != ISSUED);
    }
    Trial changed = t;
    assert(advance(&changed, EMPTY, 0, start + 13011, 10) == CANCELLED);
    assert(advance(&t, EMPTY, 1, start + 13011, 10) == ISSUED);
    for (int i = 0; i < 1000; ++i) {
        confirmTrial(&t, start + 14000 + i*500);
        assert(advance(&t, i % 5, 1, start + 14000 + i*500, 9) == ISSUED);
    }
}

int main(void)
{
    topology();
    Trial t = {0};
    for (int i = 0; i < 120; ++i) {
        advance(&t, i < 50 ? STORAGE : EMPTY, 1, i*500, 5);
        confirmTrial(&t, i*500);
        assert(t.phase == WATCH);
    }
    for (int i = 120; i < 220; ++i)
        assert(advance(&t, i < 170 ? MOUSE_ONLY : EMPTY, 1, i*500, 5) == WATCH);
    t = armed(1000);
    for (int i = 1; i <= 90; ++i)
        advance(&t, MOUSE_ONLY, 1, 1000 + i*500, 5);
    assert(t.phase == EXPIRED);
    t = armed(1000);
    for (int i = 1; i <= 12; ++i)
        advance(&t, INCOMPLETE, 1, 1000 + i*500, 5);
    assert(t.phase == CANCELLED);
    t = armed(1000);
    assert(advance(&t, EMPTY, 1, 1500, 3) == COUNTDOWN);
    Trial saved = t;
    assert(advance(&t, MOUSE_ONLY, 1, 2000, 3) == RECONNECTED);
    for (int i = 0; i < 6; ++i) {
        t = saved;
        Topology bad[] = { EXTRA, STORAGE, INCOMPLETE, EMPTY, EMPTY, EMPTY };
        assert(advance(&t, bad[i], i != 3, i == 4 ? 4000 : 2000,
                       i == 5 ? 2000 : 5) == CANCELLED);
    }
    testRun(1000);
    testRun(UINT32_MAX - 10000);
    puts("PASS: topology, consent, disconnect, recovery, incomplete replies, "
         "controller change, timeout, final poll, one shot, tick rollover");
    return 0;
}
