/* Experimental RAW14 temporal preparation. It must run outside the capture
 * and encoder workers, on leased snapshots and a separate result buffer.
 * Capture never waits for this result. All times are in microseconds. */
#ifndef HDRPLUS_LIVE14_H
#define HDRPLUS_LIVE14_H

#include <stdint.h>
#include <string.h>

struct hdrplus_live_frame
{
    uint32_t generation, sequence, tick, exposure;
    const uint16_t *pixels;
};

/* A completed result carries the exact source identity. The caller must
 * obtain it through a nonblocking ownership handoff before selecting it,
 * then hold that buffer unchanged through the last encoder retry. */
struct hdrplus_live_result
{
    const uint16_t *reference;
    const uint16_t *pixels;
    uint32_t generation, sequence, tick, exposure, finished;
};

static inline const uint16_t *hdrplus_live_select(const struct hdrplus_live_frame *frame,
                                                   const struct hdrplus_live_result *result,
                                                   uint32_t decision_tick, uint32_t max_latency)
{
    if (!result || !result->pixels || result->pixels == frame->pixels ||
        !frame->exposure || result->reference != frame->pixels ||
        result->generation != frame->generation || result->sequence != frame->sequence ||
        result->tick != frame->tick || result->exposure != frame->exposure ||
        result->finished - frame->tick > decision_tick - frame->tick ||
        decision_tick - frame->tick > max_latency)
        return frame->pixels;
    return result->pixels;
}

static inline int hdrplus_live_neighbor(const struct hdrplus_live_frame *frame,
                                         const struct hdrplus_live_frame *previous)
{
    if (!previous || previous->pixels == frame->pixels || !previous->pixels ||
        frame->generation != previous->generation || frame->sequence - previous->sequence != 1 ||
        !frame->exposure || frame->exposure != previous->exposure)
        return 0;
    uint32_t dt = frame->tick - previous->tick;
    return dt >= 30000 && dt <= 50000;
}

/* RAW14 is most-significant sample bits first within little-endian words. */
static inline void hdrplus_unpack14(const uint16_t *p, unsigned out[8])
{
    out[0] = p[0] >> 2;
    out[1] = ((p[0] & 3u) << 12) | (p[1] >> 4);
    out[2] = ((p[1] & 15u) << 10) | (p[2] >> 6);
    out[3] = ((p[2] & 63u) << 8) | (p[3] >> 8);
    out[4] = ((p[3] & 255u) << 6) | (p[4] >> 10);
    out[5] = ((p[4] & 1023u) << 4) | (p[5] >> 12);
    out[6] = ((p[5] & 4095u) << 2) | (p[6] >> 14);
    out[7] = p[6] & 16383u;
}

static inline void hdrplus_pack14(uint16_t *p, const unsigned in[8])
{
    p[0] = (in[0] << 2) | (in[1] >> 12);
    p[1] = (in[1] << 4) | (in[2] >> 10);
    p[2] = (in[2] << 6) | (in[3] >> 8);
    p[3] = (in[3] << 8) | (in[4] >> 6);
    p[4] = (in[4] << 10) | (in[5] >> 4);
    p[5] = (in[5] << 12) | (in[6] >> 2);
    p[6] = (in[6] << 14) | in[7];
}

static inline int hdrplus_live_agree(unsigned a, unsigned b, unsigned white, unsigned limit)
{
    unsigned difference = a > b ? a - b : b - a;
    return a < white && b < white && difference <= limit;
}

/* Bounded, independent two-row work item. Only the owned result is written.
 * Even y and whole packed groups preserve the Bayer lattice and RAW14 layout.
 * Callers prefill the result from the current frame before applying the crop
 * and publish only after every scheduled row pair is done. */
static inline void hdrplus_live_rows14(const uint16_t *reference, const uint16_t *previous,
                                         uint16_t *result, unsigned pitch_words, unsigned width,
                                         unsigned white, unsigned tolerance)
{
    for (unsigned group = 0; group < width / 8; group++, reference += 7, previous += 7, result += 7)
    {
        unsigned a[8], b[8], c[8], d[8];
        hdrplus_unpack14(reference, a);
        hdrplus_unpack14(reference + pitch_words, b);
        hdrplus_unpack14(previous, c);
        hdrplus_unpack14(previous + pitch_words, d);
        for (unsigned x = 0; x < 8; x += 2)
        {
            if (hdrplus_live_agree(a[x], c[x], white, tolerance) &&
                hdrplus_live_agree(a[x + 1], c[x + 1], white, tolerance) &&
                hdrplus_live_agree(b[x], d[x], white, tolerance) &&
                hdrplus_live_agree(b[x + 1], d[x + 1], white, tolerance))
            {
                a[x] = (a[x] + c[x] + 1) >> 1;
                a[x + 1] = (a[x + 1] + c[x + 1] + 1) >> 1;
                b[x] = (b[x] + d[x] + 1) >> 1;
                b[x + 1] = (b[x + 1] + d[x + 1] + 1) >> 1;
            }
        }
        hdrplus_pack14(result, a);
        hdrplus_pack14(result + pitch_words, b);
    }
}

typedef int (*hdrplus_live_continue)(void *context);

/* Work item for an optional producer. result remains empty on cancellation,
 * so an encoder can never select a half-written image. The caller leases
 * all three frames until this function returns. */
static inline int hdrplus_live_prepare(const struct hdrplus_live_frame *frame,
                                        const struct hdrplus_live_frame *previous,
                                        uint16_t *output, unsigned pitch, unsigned rows,
                                        unsigned x, unsigned y, unsigned w, unsigned h,
                                        unsigned white, unsigned tolerance,
                                        hdrplus_live_continue proceed, void *context,
                                        struct hdrplus_live_result *result)
{
    *result = (struct hdrplus_live_result){0};
    if (!hdrplus_live_neighbor(frame, previous) || !output || output == previous->pixels ||
        output == frame->pixels || !frame->pixels || !proceed ||
        pitch > 16384 || rows > 8192 || (x & 7) || (y & 1) || !w || (w & 7) ||
        !h || (h & 1) || y > rows || h > rows - y ||
        x / 8 * 7 > pitch || w / 8 * 7 > pitch - x / 8 * 7 ||
        !white || white > 16383 || !tolerance)
        return 0;
    unsigned start = x / 8 * 7;
    for (unsigned row = 0; row < rows; row += 2)
    {
        if (!proceed(context))
            return 0;
        unsigned offset = row * pitch;
        unsigned pair_rows = row + 1 < rows ? 2 : 1;
        memcpy(output + offset, frame->pixels + offset, pair_rows * pitch * sizeof(*output));
        if (row >= y && row - y < h)
            hdrplus_live_rows14(frame->pixels + offset + start, previous->pixels + offset + start,
                                 output + offset + start, pitch, w, white, tolerance);
    }
    if (!proceed(context))
        return 0;
    result->reference = frame->pixels;
    result->pixels = output;
    result->generation = frame->generation;
    result->sequence = frame->sequence;
    result->tick = frame->tick;
    result->exposure = frame->exposure;
    /* The caller samples the local clock just before making the result
     * visible and supplies finished. Until then the result stays private. */
    return 1;
}

#endif
