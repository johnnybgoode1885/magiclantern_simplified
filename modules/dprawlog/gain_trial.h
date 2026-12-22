#ifndef DPRAWLOG_GAIN_TRIAL_H
#define DPRAWLOG_GAIN_TRIAL_H

#include <stdint.h>

enum { GAIN_NONE, GAIN_PATCH, GAIN_STOCK };

#ifdef DPRAWLOG_SYNTHETIC
static const uint32_t gain_iso100[4] = {1, 2, 3, 4};
static const uint32_t gain_iso200[4] = {5, 6, 7, 8};
#define GAIN_TRIAL_AVAILABLE 1
#elif __has_include("gain_private.h")
#include "gain_private.h"
#define GAIN_TRIAL_AVAILABLE 1
#else
#define GAIN_TRIAL_AVAILABLE 0
static const uint32_t gain_iso100[4] = {0};
static const uint32_t gain_iso200[4] = {0};
#endif

struct gain_trial {
    unsigned phase, field;
    unsigned changed, patch_complete, ram_restored, stock_complete;
    unsigned patch_cookie, stock_cookie;
    volatile uint32_t *slot;
};

/* Caller already checked the bus, Canon DPRAW predicate, source address,
 * length, terminator and ROM signatures. The trace contains sent data. */
static inline void gain_begin(struct gain_trial *trial, volatile uint32_t *source,
                              uint32_t report[4], unsigned cookie)
{
    if (!GAIN_TRIAL_AVAILABLE || !trial->phase || trial->field >= 4)
        return;
    for (unsigned i = 0; i < 4; i++) {
        if (report[i] != gain_iso100[i])
            return;
    }
    if (trial->phase == GAIN_STOCK) {
        trial->stock_cookie = cookie;
    } else if (!trial->changed) {
        trial->slot = source + trial->field;
        trial->patch_cookie = cookie;
        *trial->slot = gain_iso200[trial->field];
        trial->changed = 1;
        report[trial->field] = gain_iso200[trial->field];
    }
}

static inline void gain_restore_ram(struct gain_trial *trial)
{
    volatile uint32_t *slot = trial->slot;
    if (!slot)
        return;
    if (*slot == gain_iso200[trial->field])
        *slot = gain_iso100[trial->field];
    trial->ram_restored = *slot == gain_iso100[trial->field];
    trial->slot = 0;
}

static inline void gain_end(struct gain_trial *trial, unsigned cookie, int confirmed)
{
    if (trial->phase == GAIN_PATCH && cookie == trial->patch_cookie) {
        gain_restore_ram(trial);
        trial->patch_complete = !!confirmed;
    } else if (trial->phase == GAIN_STOCK && cookie == trial->stock_cookie && confirmed) {
        trial->stock_complete = 1;
    }
}

#endif
