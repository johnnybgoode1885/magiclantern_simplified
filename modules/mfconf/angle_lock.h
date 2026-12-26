#ifndef MF_ANGLE_LOCK_H
#define MF_ANGLE_LOCK_H

#include "exposure_plans.h"

/* Canon normal movie limits, 5D4 manual, Settable Shutter Speeds.
 * PROP_VIDEO_MODE expresses the selected recording rate in hundredths,
 * unlike the variable standby cadence. Never use a playback or LV rate. */
static inline unsigned movie_min_den(unsigned fps)
{
    switch (fps)
    {
        case 23980: case 24000: case 25000: return 25;
        case 29970: return 30;
        case 50000: return 50;
        case 59940: return 60;
        case 100000: return 100;
        case 119880: return 125;
        default: return 0;
    }
}

static inline struct angle_plan angle_lock_plan(unsigned fps, unsigned target,
                                                const uint16_t *labels)
{
    unsigned min_den = movie_min_den(fps);
    struct angle_plan p = angle_for(fps, target, 0, labels);
    if (!min_den || p.den < min_den || p.den > 4000)
        return (struct angle_plan){0};
    return p;
}

enum angle_phase { ANGLE_IDLE, ANGLE_SETTLING, ANGLE_SENT, ANGLE_VERIFY, ANGLE_MATCH, ANGLE_FAILED };
struct angle_control {
    enum angle_phase phase;
    unsigned fps, target, observed, request;
    uint32_t since, matched_since;
};

/* Single writer in the existing shoot task. Never sleep in that task.
 * A changed rate or user setting must settle again before dispatch.
 * Only a matching Tv readback confirms success. A rejected write latches
 * a fault until the operator explicitly rearms the control. */
static inline unsigned angle_step(struct angle_control *c, uint32_t now,
    unsigned fps, unsigned target, unsigned observed, unsigned wanted, int ready)
{
    if (c->phase == ANGLE_FAILED) return 0;
    if (c->phase == ANGLE_SENT || c->phase == ANGLE_VERIFY)
    {
        /* Reject a transient echo followed by a Canon clamp. Allow a
         * format change to supersede an outstanding request, but never
         * have two writes in flight during the confirmation window. */
        if (observed == c->request && c->phase == ANGLE_SENT)
        {
            c->phase = ANGLE_VERIFY;
            c->matched_since = now;
            return 0;
        }
        if (observed == c->request)
        {
            if (now - c->matched_since < 100) return 0;
            c->phase = ANGLE_IDLE;
        }
        else
        {
            c->phase = ANGLE_SENT;
            if (now - c->since < 1000) return 0;
            if (fps == c->fps && target == c->target)
            {
                c->phase = ANGLE_FAILED;
                return 0;
            }
            c->phase = ANGLE_IDLE;
        }
    }
    if (!ready || !wanted || !observed)
    {
        c->phase = ANGLE_IDLE;
        return 0;
    }
    if (observed == wanted)
    {
        c->phase = ANGLE_MATCH;
        return 0;
    }
    if (c->phase != ANGLE_SETTLING || c->fps != fps || c->target != target ||
        c->observed != observed || c->request != wanted)
    {
        *c = (struct angle_control){ANGLE_SETTLING, fps, target, observed, wanted, now, 0};
        return 0;
    }
    if (now - c->since < 400) return 0;
    c->phase = ANGLE_SENT;
    c->since = now;
    return wanted;
}
#endif
