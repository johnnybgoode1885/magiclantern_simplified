#ifndef MF_SHOT_MATH_H
#define MF_SHOT_MATH_H
#include <stdint.h>

/* 70D bulb_nd. Use the nominal shutter label, including sub-ms speeds.
 * Compute in microseconds and delay rounding until after ND scaling.
 * Below Tv 70 the table stores tenths of seconds, then denominators. */
static inline uint64_t nd_duration_us(unsigned tv, unsigned label, unsigned half_ev)
{
    if (tv < 16 || tv > 160 || !label || label > 8000 || half_ev > 32) return 0;
    uint64_t num = tv < 70 ? 100000ULL*label : 1000000ULL;
    uint64_t den = tv < 70 ? 1 : label;
    num <<= half_ev/2;
    if (half_ev & 1) { num *= 141421; den *= 100000; }
    return (num+den/2)/den;
}

struct interval_plan {
    unsigned frames, span, playback10;
};

static inline struct interval_plan interval_plan_for(unsigned interval, unsigned seconds,
                                                       unsigned fps)
{
    if (!interval || interval > 3600 || seconds < 1 || seconds > 86400 ||
        fps < 1 || fps > 120) return (struct interval_plan){0};
    /* First shot at zero. The requested window excludes its right edge. */
    unsigned count = 1 + (seconds-1)/interval;
    return (struct interval_plan){count, (count-1)*interval, (10*count+fps/2)/fps};
}
#endif
