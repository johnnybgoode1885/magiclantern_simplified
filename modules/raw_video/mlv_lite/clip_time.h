#ifndef CLIP_TIME_H
#define CLIP_TIME_H
/* Writer ticks are the low 32 bits of the microsecond clock and wrap every
 * 71.6 minutes. Clip time adds the signed step since the previous tick, so it
 * stays right for any clip length. Steps may go back, for frames written after
 * the newest queued one was looked at. Writer task only. */
static struct { uint32_t origin, last; int64_t us; int valid; } clip_time;

static uint64_t clip_time_us(uint32_t tick, uint32_t first_tick)
{
    if (!clip_time.valid || clip_time.origin != first_tick)
    {
        clip_time.origin = clip_time.last = first_tick;
        clip_time.us = 0;
        clip_time.valid = 1;
    }
    clip_time.us += (int32_t)(tick - clip_time.last);
    clip_time.last = tick;
    return clip_time.us > 0 ? clip_time.us : 0;
}
#endif
