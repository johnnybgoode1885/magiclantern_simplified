#ifndef FHD_NEIGHBORS_H
#define FHD_NEIGHBORS_H
#include "fhd_lj_geometry.h"

/* M10 94e2eff tools/m10ljmlv.py repaired(): compare each row to BOTH
 * neighbours. Sparse RAW14 observations only. Do not import repair or
 * tuned thresholds. Exact repeats can have zero nearest-neighbour cost. */
enum { ROWS_N = 8, ROW_WORDS = 16 };
struct row_grid { uint16_t pixels[ROWS_N][ROW_WORDS]; };
struct row_check {
    struct row_grid history[2];
    unsigned valid, pairs, repeats, partial, last_mask, last_frame;
    unsigned triplets, peak_sum, peak_frame, peak_row;
};

static inline void row_sample(struct row_grid *g, const volatile uint16_t *slot,
                              const struct lj_window *w)
{
    slot += lj_input_offset(w)/2;
    for (unsigned y = 0; y < ROWS_N; y++)
    {
        unsigned row = y*(w->height-1u)/(ROWS_N-1);
        const volatile uint16_t *p = slot + row*(LJ_CAPTURE_PITCH/2);
        for (unsigned x = 0; x < ROW_WORDS; x++)
        {
            unsigned group = (2*x+1)*(w->width/8)/(2*ROW_WORDS);
            g->pixels[y][x] = p[group*7] >> 2;
        }
    }
}

static inline unsigned row_delta(const uint16_t *a, const uint16_t *b)
{
    unsigned sum = 0;
    for (unsigned x = 0; x < ROW_WORDS; x++)
        sum += a[x] > b[x] ? a[x]-b[x] : b[x]-a[x];
    return sum;
}

/* Capture task only. Reset valid on every missing or scratch capture. */
static inline void row_push(struct row_check *c, const struct row_grid *g, unsigned frame)
{
    unsigned mask = 0;
    if (c->valid)
    {
        c->pairs++;
        if (c->valid == 2) c->triplets++;
        for (unsigned y = 0; y < ROWS_N; y++)
        {
            const uint16_t *mid = c->history[1].pixels[y];
            unsigned diff = row_delta(mid,g->pixels[y]);
            if (!diff) mask |= 1u << y;
            if (c->valid == 2)
            {
                unsigned prev = row_delta(mid,c->history[0].pixels[y]);
                unsigned score = prev < diff ? prev : diff;
                if (score > c->peak_sum)
                {
                    c->peak_sum = score;
                    c->peak_frame = frame-1;
                    c->peak_row = y;
                }
            }
        }
        if (mask)
        {
            c->last_mask = mask;
            c->last_frame = frame;
            if (mask == (1u<<ROWS_N)-1) c->repeats++;
            else c->partial++;
        }
        c->history[0] = c->history[1];
    }
    c->history[1] = *g;
    if (c->valid < 2) c->valid++;
}
#endif
