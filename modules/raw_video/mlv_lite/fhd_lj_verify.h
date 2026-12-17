#ifndef FHD_LJ_VERIFY_H
#define FHD_LJ_VERIFY_H

#include "fhd_lj_geometry.h"

/* EOS R efb84363a src/rectest_r.c compares a source copy to the decoded
 * frame. On 5D4 sample a held slot instead, before the encoder owns it
 * and after Stop. First pixel of each RAW14 group is word[0] >> 2. */
/* Canon combined DHT, 14-bit SOF, predictor 1. The first pair
 * at 1023 followed by zero residuals produces a predictable prefix. A fully white JPEG cannot represent an unclipped first
 * source pixel. Only inspect the pinned RAW14 word for candidates. */
static inline int lj_white_mismatch(const volatile uint8_t *p, uint32_t size,
                                    unsigned bits, const volatile uint16_t *first)
{
    if (bits!=10 || size<110 || p[86]!=0xff || p[87]!=0xda ||
        p[88]!=0 || p[89]!=10 || p[95]!=1) return 0;
    /* Canon's category 13 code is 0x1fe (9 bits), for an initial
     * difference of 1023 - 8192 in each component. Category zero is
     * 0x1c (5 bits). Generate the prefix without a captured JPEG. */
    const unsigned delta = (1u << 13) - 1u + 1023u - 8192u;
    const unsigned initial = (0x1feu << 13) | delta;
    unsigned index = 98;
    for (unsigned i = 0; i < 88; i += 8)
    {
        unsigned byte = 0;
        for (unsigned j = i; j < i + 8; j++)
        {
            unsigned bit = j < 44 ? (initial >> (21 - j % 22)) & 1u
                                  : (0x1cu >> (4 - (j - 44) % 5)) & 1u;
            byte = (byte << 1) | bit;
        }
        if (index >= size || p[index++] != byte) return 0;
        if (byte == 0xff && (index >= size || p[index++] != 0)) return 0;
    }
    return ((*first>>2)+8)/16 < 1023;
}

struct lj_samples { uint16_t word[9]; };

static inline struct lj_samples lj_sample(const volatile uint16_t *slot,
                                          const struct lj_window *w)
{
    struct lj_samples s;
    for (unsigned i = 0; i < 3; i++)
    {
        unsigned y = i == 0 ? 0 : i == 1 ? w->height * 9 / 10 : w->height - 1;
        const volatile uint16_t *row = slot + lj_input_offset(w)/2 + y*(LJ_CAPTURE_PITCH/2);
        s.word[i*3] = row[0];
        s.word[i*3+1] = row[w->width/16*7];
        s.word[i*3+2] = row[(w->width/8-1)*7];
    }
    return s;
}

static inline int lj_changed(const struct lj_samples *a, const struct lj_samples *b)
{
    for (unsigned i = 0; i < 9; i++)
        if (a->word[i] != b->word[i]) return 1;
    return 0;
}

static inline uint32_t lj_phase_at(uint32_t event, uint32_t now)
{
    return event && now - event < 38000 ? now - event : UINT32_MAX;
}

/* Encoder is the sole writer. Keep failures separately so normal frames
 * cannot evict them. Dump only after the encoder has drained. */
enum { LJ_TRACE_N = 32 };
struct lj_trace {
    uint32_t frame, attempt, depth, set, ready, accepted, gate, launch, phase, kick_age;
    uint32_t wait, stop, error, huff, bytes, changed;
    struct lj_samples source;
};
struct lj_history {
    uint32_t count;
    struct lj_trace entries[LJ_TRACE_N];
};

static inline void lj_remember(struct lj_history *h, const struct lj_trace *job)
{
    h->entries[h->count++ % LJ_TRACE_N] = *job;
}
#endif
