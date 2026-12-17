/* Selected-card estimate for the two ML-only FHD writers. A new window
 * belongs to one clip. No file I/O, recording control or card selection. */
#ifndef FHD_REMAINING_H
#define FHD_REMAINING_H
#include <stdint.h>

struct remaining_window {
    uint64_t bytes, rate;
    uint32_t frames, start_ms;
};

/* Use recent bytes per saved frame at the target cadence, including AUDF.
 * Write bursts and slower storage should not inflate the available time.
 * Returns -1 while warming up, stalled or missing trustworthy free space. */
static inline int remaining_seconds(struct remaining_window *w, uint32_t now,
    uint64_t bytes, uint32_t frames, unsigned fps_milli, uint64_t initial,
    uint64_t current, uint64_t used, uint64_t reserve, int reliable)
{
    uint32_t elapsed = now - w->start_ms;
    if (!reliable || elapsed > 4000 || bytes < w->bytes || frames < w->frames ||
        (fps_milli != 25000 && fps_milli != 12500))
    {
        *w = (struct remaining_window){bytes, 0, frames, now};
        return -1;
    }
    if (elapsed >= 2000)
    {
        uint32_t n = frames - w->frames;
        uint64_t size = bytes - w->bytes;
        w->start_ms = now;
        w->frames = frames;
        w->bytes = bytes;
        /* Fewer than one second of frames or implausible byte count. */
        w->rate = (n >= (fps_milli+999)/1000 && n <= 128 && size && size <= (uint64_t)n*8388608)
                ? (size * fps_milli + n*1000 - 1) / (n*1000) : 0;
    }
    if (!w->rate) return -1;
    uint64_t left = initial > used ? initial - used : 0;
    if (current < left) left = current;
    if (left <= reserve) return 0;
    uint64_t seconds = (left - reserve) / w->rate;
    return seconds > 359999 ? 359999 : (int)seconds;
}
#endif
