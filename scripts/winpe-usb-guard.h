// SPDX-License-Identifier: BSD-2-Clause-Patent
// Policy for the one-shot K60 USB experiment. All times are monotonic ms.
#ifndef K60_USB_GUARD_H
#define K60_USB_GUARD_H
#include <stdint.h>

typedef struct {
    unsigned roots, hubs, expected, read, rootEmpty, source, mouse, disk;
    int error, other;
} Bus;

typedef enum { INCOMPLETE, EXTRA, STORAGE, MOUSE_ONLY, EMPTY } Topology;

// Called only for successful, full-length port replies. Do not infer an
// empty port from a missing hub, device ID 0000:0000 or a truncated list.
static void observePort(Bus *b, int root, unsigned port, unsigned status,
                        int hub, unsigned vid, unsigned pid, unsigned config)
{
    b->read++;
    if (status == 0) { // NoDeviceConnected
        if (root && port >= 1 && port <= 2) b->rootEmpty |= 1u << (port - 1);
        return;
    }
    if (status == 1 && !vid && !pid && !config) {
        b->error = 1; // transient during removal
        return;
    }
    if (status == 1 && config == 1) { // DeviceConnected
        if (root && port == 1 && hub && vid == 0x05e3 && pid == 0x0610) {
            b->source++;
            return;
        }
        if (!root && !hub && vid == 0x18f8 && pid == 0x1286) {
            b->mouse++;
            return;
        }
    }
    if (vid == 0x0781 && pid == 0x5591) b->disk++;
    else b->other = 1;
}

static Topology classify(const Bus *b)
{
    if (b->disk) return STORAGE;
    if (b->other || b->hubs > 1 || b->roots > 1 || b->mouse > 1) return EXTRA;
    if (b->error || b->roots != 1 || b->read != b->expected) return INCOMPLETE;
    if (b->rootEmpty == 2 && b->source == 1 && b->hubs == 1 && b->mouse == 1)
        return MOUSE_ONLY;
    if (b->rootEmpty == 3 && !b->source && !b->hubs && !b->mouse && b->read == 2)
        return EMPTY;
    return INCOMPLETE;
}

typedef enum { WATCH, ARMED, SETTLING, COUNTDOWN, CHECK_AGAIN, ISSUED,
               CANCELLED, RECONNECTED, EXPIRED } Phase;
typedef struct {
    Phase phase;
    uint32_t confirmed, since, last;
    unsigned samples;
} Trial;

enum { QUIET_MS = 10000, GAP_MS = 1500, DEADLINE_MS = 45000 };

static int canConfirm(const Trial *t, uint32_t now)
{
    return t->phase == WATCH && t->samples >= 3 && now - t->last <= GAP_MS;
}

static void confirmTrial(Trial *t, uint32_t now)
{
    if (canConfirm(t, now))
        *t = (Trial){ .phase = ARMED, .confirmed = now, .last = now };
}

// A request is consumed once. A second complete poll must agree immediately
// before launch. Any ambiguous sample during the countdown cancels the run.
static Phase advance(Trial *t, Topology view, int sameController,
                     uint32_t now, uint32_t scanDuration)
{
    int fresh = scanDuration <= GAP_MS;
    int gap = now - t->last > GAP_MS;
    t->last = now;
    if (t->phase == WATCH) {
        if (!sameController || gap || !fresh || view != MOUSE_ONLY) t->samples = 0;
        if (fresh && view == MOUSE_ONLY && t->samples < 3) ++t->samples;
        return WATCH;
    }
    if (t->phase >= ISSUED) return t->phase;
    if (now - t->confirmed >= DEADLINE_MS) return t->phase = EXPIRED;
    if (!sameController || gap || !fresh || view == EXTRA || view == STORAGE)
        return t->phase = CANCELLED;
    if (t->phase == ARMED && view == MOUSE_ONLY) return ARMED;
    if (t->phase == ARMED) {
        t->since = now;
        t->phase = SETTLING;
    }
    // Windows can briefly retain a dead hub interface while removing it.
    // This period contributes no time towards the ten empty seconds.
    if (t->phase == SETTLING) {
        if (now - t->since > 5000) return t->phase = CANCELLED;
        if (view == INCOMPLETE) return SETTLING;
        if (view == EMPTY) {
            t->phase = COUNTDOWN;
            t->samples = 1;
            t->since = now;
            return COUNTDOWN;
        }
    }
    if (view == MOUSE_ONLY) return t->phase = RECONNECTED;
    if (view != EMPTY) return t->phase = CANCELLED;
    if (t->phase == CHECK_AGAIN) return t->phase = ISSUED;
    if (++t->samples >= 15 && now - t->since >= QUIET_MS)
        t->phase = CHECK_AGAIN;
    return t->phase;
}

#endif
