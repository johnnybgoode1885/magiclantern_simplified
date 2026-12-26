/* Faster decoder for the same two-channel, predictor 1 frames as lj_play.h.
 * Same checks, same result. Keeps up to 32 bits ready instead of pulling byte by byte. */
#ifndef LONGEXP_FAST_H
#define LONGEXP_FAST_H
#include "../raw_video/mlv_lite/lj_play.h"

struct fast_bits { const uint8_t *p, *end; uint32_t acc; unsigned n, fake; };

/* At least 25 bits. Past the end of the data these are zeros, counted in fake. */
static inline __attribute__((always_inline)) void fast_fill(struct fast_bits *b)
{
    while (b->n <= 24)
    {
        unsigned v = 0;
        if (b->p < b->end && (*b->p != 255 || (b->p + 1 < b->end && !b->p[1])))
        {
            v = *b->p++;
            if (v == 255) b->p++;
        }
        else b->fake += 8;
        b->acc |= v << (24 - b->n);
        b->n += 8;
    }
}

/* Codes longer than 8 bits. Returns length << 8 | category, or 0. */
static __attribute__((noinline)) unsigned fast_long(const struct play_codes *t, uint32_t acc)
{
    for (unsigned i = 9; i <= 16; i++)
    {
        const unsigned k = (acc >> (32 - i)) - t->first[i];
        if (k < t->count[i]) return i << 8 | t->symbol[t->base[i] + k];
    }
    return 0;
}

static __attribute__((noinline, optimize("O2"))) int fast_rows(struct play_jpeg *j, const unsigned *sel, unsigned precision,
                                                               unsigned w, unsigned h, play_line_fn line, void *opaque)
{
    const unsigned limit = 1u << precision;
    const struct play_codes *const t[2] = { &j->table[sel[0]], &j->table[sel[1]] };
    struct fast_bits b = { .p = j->p, .end = j->end };
    unsigned first[2] = { limit / 2, limit / 2 };
    for (unsigned y = 0; y < h; y++)
    {
        unsigned last[2] = { first[0], first[1] }, bad = 0;
        for (unsigned x = 0; x < w; x++)
        {
            const unsigned c = x & 1;
            fast_fill(&b);
            unsigned e = t[c]->fast[b.acc >> 24];
            if (!e && !(e = fast_long(t[c], b.acc))) return 0;
            const unsigned len = e >> 8, cat = e & 255;
            if (cat > precision) return 0;
            b.acc = len < 32 ? b.acc << len : 0; b.n -= len;
            if (cat)
            {
                if (b.n < cat) fast_fill(&b);
                unsigned diff = b.acc >> (32 - cat);
                b.acc <<= cat; b.n -= cat;
                if (!(diff >> (cat - 1))) diff -= (1u << cat) - 1;
                last[c] += diff;
            }
            bad |= last[c];
            j->row[x] = last[c];
            if (x < 2) first[c] = last[c];
        }
        /* A value out of range, or data that ran out. */
        if (bad >= limit || b.fake > b.n) return 0;
        if (!line(opaque, y, j->row, w, precision)) return 0;
    }
    if (b.n - b.fake >= 8) return 0;
    j->p = b.p;
    return 1;
}

static int fast_decode(struct play_jpeg *j, const uint8_t *data, unsigned len, unsigned w, unsigned h, play_line_fn line, void *opaque)
{
    if (!j || !data || !line || !w || (w & 1) || w > 2248 || !h || h > 1265 || len < 4 || data[0] != 255 || data[1] != 216) return 0;
    memset(j, 0, sizeof(*j));
    unsigned precision = 0, ids[2] = {0}, sel[2] = {0};
    j->end = data + len;
    j->p = data + 2;
    for (;;)
    {
        const uint8_t *p = j->p;
        if (j->end - p < 4 || p[0] != 255) return 0;
        const unsigned marker = p[1], n = p[2] * 256 + p[3];
        if (n < 2 || n + 2 > (unsigned)(j->end - p)) return 0;
        j->p += n + 2; p += 4;
        if (marker == 196) { if (!play_dht(j, p, n - 2)) return 0; }
        else if (marker == 195)
        {
            if (precision || n != 14 || p[5] != 2 || p[7] != 17 || p[10] != 17 || p[8] || p[11] || p[6] == p[9] ||
                (unsigned)(p[1] * 256 + p[2]) != h || (unsigned)(p[3] * 256 + p[4]) != w / 2) return 0;
            precision = p[0]; ids[0] = p[6]; ids[1] = p[9];
            if (precision != 14 && precision != 12 && precision != 10) return 0;
        }
        else if (marker == 218)
        {
            if (!precision || n != 10 || p[0] != 2 || p[1] != ids[0] || p[3] != ids[1] || p[5] != 1 || p[6] || p[7]) return 0;
            for (unsigned c = 0; c < 2; c++)
            {
                const unsigned v = p[2 + c * 2];
                if ((v != 0 && v != 16) || !j->table[v >> 4].present) return 0;
                sel[c] = v >> 4;
            }
            break;
        }
        else return 0;
    }
    if (!fast_rows(j, sel, precision, w, h, line, opaque)) return 0;
    /* Only zero padding to a four-byte boundary may follow the end marker. */
    if (j->end - j->p < 2 || j->end - j->p > 5 || j->p[0] != 255 || j->p[1] != 217) return 0;
    j->p += 2;
    while (j->p < j->end) if (*j->p++) return 0;
    return 1;
}
#endif
