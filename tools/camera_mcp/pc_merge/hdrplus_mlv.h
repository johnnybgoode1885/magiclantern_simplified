/* A silent series: whole-sensor 14 bit frames with their dark columns, in one
 * MLV from the camera. Gives the merge the same view of them as of CR2s. PC
 * only. Magic Lantern's block layout, little endian. */
#ifndef HDRPLUS_MLV_H
#define HDRPLUS_MLV_H

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hdrplus_session.h"

enum
{
    HM_DARK = 48,           /* dark columns needed for the black level of a row */
    HM_NEAR = 16,           /* and rows to each side that share it */
};

struct hm_series
{
    FILE *file[2];                          /* the second one from 4 GB on */
    unsigned width, height, frames;         /* whole rows */
    unsigned x, y, right, bottom;           /* the picture in them */
    struct cr2_photo photo;
    uint64_t *at;                           /* of the frames' data */
    unsigned black, read16, gain;           /* noise, as in struct hb_burst */
    unsigned repaired;                      /* hot and dead pixels in the last frame */
    uint8_t *packed;
    uint16_t *row;                          /* a whole frame, unpacked */
    float *level;                           /* black per row */
};

static uint32_t hm_u32(const uint8_t *p) { return cr2_u32(p); }

static void hm_close(struct hm_series *m)
{
    for (unsigned i = 0; i < 2; i++) if (m->file[i]) fclose(m->file[i]);
    free(m->at); free(m->packed); free(m->row); free(m->level);
    memset(m, 0, sizeof(*m));
}

/* Reads all blocks. A series that was cut short keeps its whole frames. */
static int hm_blocks(struct hm_series *m, unsigned part, const char *name, unsigned *room, unsigned *bits, unsigned *white)
{
    uint8_t b[256];
    uint64_t at = 0, end;
    struct cr2_photo *p = &m->photo;
    FILE *const in = m->file[part] = fopen(name, "rb");
    if (!in || fseeko(in, 0, SEEK_END)) return 0;
    end = ftello(in);
    while (at + 16 <= end)
    {
        memset(b, 0, sizeof(b));
        if (fseeko(in, at, SEEK_SET) || fread(b, 1, sizeof(b), in) < 16) break;
        const uint32_t size = hm_u32(b + 4);
        if (size < 16) break;
        if (at + size > end) break;
        if (!at && memcmp(b, "MLVI", 4)) return 0;
        if (!memcmp(b, "RAWI", 4))
        {
            const uint8_t *r = b + 20;      /* struct raw_info */
            m->height = hm_u32(r + 8);
            m->width = hm_u32(r + 12);
            *bits = hm_u32(r + 24);
            m->black = hm_u32(r + 28);
            *white = hm_u32(r + 32);
            m->y = hm_u32(r + 52);
            m->x = hm_u32(r + 56);
            m->bottom = hm_u32(r + 60);
            m->right = hm_u32(r + 64);
        }
        else if (!memcmp(b, "EXPO", 4))
        {
            const uint64_t us = hm_u32(b + 32) | (uint64_t)hm_u32(b + 36) << 32;
            p->iso = hm_u32(b + 20);
            if (us && us < 1u << 31) { p->shutter_num = us; p->shutter_den = 1000000; }
        }
        else if (!memcmp(b, "LENS", 4)) p->aperture_num = cr2_u16(b + 20);
        else if (!memcmp(b, "WBAL", 4) && hm_u32(b + 24) && hm_u32(b + 28) && hm_u32(b + 32))
        {
            /* Magic Lantern stores what grey reads in each colour, so a
             * smaller number needs more gain. */
            const double g = 1024.0 * hm_u32(b + 28);
            p->balance[0] = g / hm_u32(b + 24);
            p->balance[1] = 1024;
            p->balance[2] = g / hm_u32(b + 32);
        }
        else if (!memcmp(b, "RTCI", 4) && cr2_u16(b + 22) >= 1)
            snprintf(p->date, sizeof(p->date), "%04u:%02u:%02u %02u:%02u:%02u", (cr2_u16(b + 26) + 1900u) % 10000,
                     (cr2_u16(b + 24) + 1u) % 100, cr2_u16(b + 22) % 100u, cr2_u16(b + 20) % 100u,
                     cr2_u16(b + 18) % 100u, cr2_u16(b + 16) % 100u);
        else if (!memcmp(b, "VIDF", 4))
        {
            const uint64_t data = 32 + (uint64_t)hm_u32(b + 28);
            if (!m->width || size < data + (uint64_t)m->width * m->height * 14 / 8) return 0;
            if (m->frames == *room)
            {
                *room = *room ? 2 * *room : 64;
                uint64_t *more = realloc(m->at, *room * sizeof(*more));
                if (!more) return 0;
                m->at = more;
            }
            /* The camera's own word for the exposure: Canon's shutter
             * value counts shorter lines. */
            if (data >= 64 && !memcmp(b + 32, "NSGT", 4) && hm_u32(b + 52))
            {
                p->shutter_num = hm_u32(b + 52);
                p->shutter_den = 1000000;
            }
            m->at[m->frames++] = (uint64_t)part << 63 | (at + data);
        }
        at += size;
    }
    return 1;
}

static int hm_open(struct hm_series *m, const char *name)
{
    unsigned room = 0, bits = 0, white = 0;
    char next[4096];
    memset(m, 0, sizeof(*m));
    m->photo = (struct cr2_photo){ .model = 0x80000349, .shutter_den = 1, .aperture_num = 0, .aperture_den = 100,
        .balance = { 2048, 1024, 1536 }, .orientation = 1, .date = "2000:01:01 00:00:00" };
    struct cr2_photo *p = &m->photo;
    if (!hm_blocks(m, 0, name, &room, &bits, &white)) return 0;
    const unsigned here = m->frames;
    if (strlen(name) > 4 && strlen(name) < sizeof(next))
    {
        strcpy(next, name);
        strcpy(next + strlen(next) - 3, "M00");
        if (!hm_blocks(m, 1, next, &room, &bits, &white)) m->frames = here;
    }
    if (!m->frames || bits != 14 || m->width % 8 || m->width > 8192 || m->height > 6144 ||
        m->x < HM_DARK + 32 || m->x >= m->right || m->y >= m->bottom || m->right > m->width || m->bottom > m->height ||
        (m->x | m->y) & 1 || !p->iso || !p->shutter_num || !m->black || white <= m->black || white > 16383)
        return 0;
    if (!p->aperture_num) p->aperture_num = 100;
    /* What the merge can take. */
    p->x = m->x;
    p->y = m->y;
    p->width = (m->right - m->x) / HB_STEP * HB_STEP;
    p->height = (m->bottom - m->y) / HB_STEP * HB_STEP;
    p->x += (m->right - m->x - p->width) / 4 * 2;
    p->y += (m->bottom - m->y - p->height) / 4 * 2;
    p->white = white;
    m->packed = malloc((size_t)m->width * m->height * 14 / 8);
    m->row = malloc((size_t)m->width * m->height * 2);
    m->level = malloc(m->height * sizeof(float));
    return m->packed && m->row && m->level;
}

static void hm_unpack(const uint8_t *in, uint16_t *out, unsigned pixels)
{
    for (; pixels; pixels -= 8, in += 14, out += 8)
    {
        unsigned w[7];
        for (unsigned i = 0; i < 7; i++) w[i] = cr2_u16(in + 2 * i);
        out[0] = w[0] >> 2;
        out[1] = (w[0] & 3) << 12 | w[1] >> 4;
        out[2] = (w[1] & 15) << 10 | w[2] >> 6;
        out[3] = (w[2] & 63) << 8 | w[3] >> 8;
        out[4] = (w[3] & 255) << 6 | w[4] >> 10;
        out[5] = (w[4] & 1023) << 4 | w[5] >> 12;
        out[6] = (w[5] & 4095) << 2 | w[6] >> 14;
        out[7] = w[6] & 16383;
    }
}

/* Read frame n and give every row the same black level, taken from its dark
 * columns and those of the rows around it. Returns 0 if it cannot be read. */
static int hm_frame(struct hm_series *m, unsigned n)
{
    const unsigned w = m->width, h = m->height, x0 = 16, x1 = m->x - HS_BORDER;
    if (n >= m->frames) return 0;
    FILE *const in = m->file[m->at[n] >> 63];
    if (fseeko(in, m->at[n] & INT64_MAX, SEEK_SET) || fread(m->packed, w * 14 / 8, h, in) != h) return 0;
#pragma omp parallel for
    for (unsigned y = 0; y < h; y++)
    {
        const uint16_t *row = m->row + y * w;
        hm_unpack(m->packed + (size_t)y * w * 14 / 8, m->row + y * w, w);
        unsigned sum = 0;
        for (unsigned x = x0; x < x1; x++) sum += row[x];
        m->level[y] = (float)sum / (x1 - x0);
    }
    double *all = malloc((h + 1) * sizeof(double));
    if (!all) return 0;
    all[0] = 0;
    for (unsigned y = 0; y < h; y++) all[y + 1] = all[y] + m->level[y];
#pragma omp parallel for
    for (unsigned y = 0; y < h; y++)
    {
        const unsigned a = y < HM_NEAR ? 0 : y - HM_NEAR, z = y + HM_NEAR + 1 > h ? h : y + HM_NEAR + 1;
        const int shift = lrint(m->black - (all[z] - all[a]) / (z - a));
        uint16_t *row = m->row + y * w;
        for (unsigned x = 0; shift && x < w; x++)
            if (row[x] && row[x] < m->photo.white) row[x] = hb_clamp(row[x] + shift, 0, m->photo.white - 1);
    }
    free(all);
    return 1;
}

static int hm_compare(const void *a, const void *b)
{
    const float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

/* Photon noise per DN of signal, * 4096, from the smooth parts of the frame in
 * m->row. The video readout has another gain than photos. fallback is for
 * pictures without enough smooth parts. */
static unsigned hm_shot_gain(const struct hm_series *m, double read, unsigned fallback)
{
    enum { SIZE = 32, MOST = 32768 };
    static float ratio[MOST];
    const struct cr2_photo *p = &m->photo;
    unsigned n = 0;
    for (unsigned y = 0; y + SIZE <= p->height; y += SIZE)
        for (unsigned x = 0; x + SIZE + 4 <= p->width; x += SIZE)
        {
            const uint16_t *a = m->row + (p->y + y) * m->width + p->x + x;
            double sum = 0, square = 0;
            unsigned top = 0, k = 0;
            for (unsigned j = 0; j < SIZE; j++)     /* the green ones */
                for (unsigned i = !(j & 1); i < SIZE; i += 6, k++)
                {
                    const uint16_t *q = a + j * m->width + i;
                    const int d = q[0] - 2 * q[2] + q[4];
                    if (q[2] > top) top = q[2];
                    sum += q[2];
                    square += (double)d * d / 6;
                }
            const double signal = sum / k - m->black;
            if (top >= p->white || signal < 8 || square / k <= read || signal * fallback / 4096 < read) continue;
            if (n < MOST) ratio[n++] = (square / k - read) / signal;
        }
    if (n < 500) return fallback;
    qsort(ratio, n, sizeof(*ratio), hm_compare);
    /* Detail only adds. The estimate of a smooth block spreads by about 12%,
     * so the lower end of them is low. The factor gives the measured noise of
     * photos at ISO 100 to 1000. */
    const double gain = ratio[n / 10] * 1.24 * 4096;
    return gain > fallback / 4.0 && gain < fallback * 4.0 ? (unsigned)gain : fallback;
}

/* Where the sensor clips. In video it can be below the level in the file. */
static unsigned hm_white(const struct hm_series *m)
{
    static unsigned level[16384];
    const struct cr2_photo *p = &m->photo;
    memset(level, 0, sizeof(level));
    for (unsigned y = 0; y < p->height; y++)
        for (unsigned x = 0; x < p->width; x++) level[m->row[(p->y + y) * m->width + p->x + x] & 16383]++;
    unsigned top = 16383, many = 0;
    while (top && many < 200) many += level[top--];
    /* Clipped samples pile up at one level, bright ones do not. */
    unsigned near = 0, below = 0;
    for (unsigned i = 0; i < 64 && top > 128; i++) { near += level[top - i + 1]; below += level[top - i - 63]; }
    return top > 10000 && top - 48 < p->white && near > 2000 && near > 4 * below ? top - 48 : p->white;
}

/* The camera does not repair video frames. A pixel far from its neighbours of
 * the same colour is hot or dead, unless the pixels right beside it stand out
 * as well: that is a star or a lamp. */
static int hm_repair(struct hm_series *m)
{
    const unsigned w = m->width;
    const struct cr2_photo *p = &m->photo;
    const double read = m->read16 / 16.0, gain = m->gain / 4096.0;
    uint16_t *copy = malloc((size_t)w * m->height * 2);
    unsigned repaired = 0;
    if (!copy) return 0;
    memcpy(copy, m->row, (size_t)w * m->height * 2);
#pragma omp parallel for reduction(+:repaired)
    for (unsigned y = p->y + 4; y < p->y + p->height - 4; y++)
        for (unsigned x = p->x + 4; x < p->x + p->width - 4; x++)
        {
            const uint16_t *q = copy + y * w + x;
            const int near[4] = { q[-2], q[2], q[-2 * (int)w], q[2 * w] };
            int lo = near[0], hi = near[0], sum = 0;
            for (unsigned i = 0; i < 4; i++)
            {
                if (near[i] < lo) lo = near[i];
                if (near[i] > hi) hi = near[i];
                sum += near[i];
            }
            const int out = *q > hi ? *q - hi : lo - *q;
            if (out <= hi - lo) continue;
            const double signal = hi > (int)m->black ? hi - (int)m->black : 0;
            if ((double)out * out < 64 * (read + gain * signal)) continue;
            int beside = 0;
            const int step[4] = { -1, 1, -(int)w, (int)w };
            for (unsigned i = 0; i < 4; i++)
            {
                const uint16_t *k = q + step[i];
                const int far = i < 2 ? (int)w : 1;     /* not across the pixel in doubt */
                beside += abs(2 * k[0] - k[-2 * far] - k[2 * far]) / 2;
            }
            if (beside * 2 > out) continue;
            m->row[y * w + x] = (sum - lo - hi) / 2;
            repaired++;
        }
    free(copy);
    m->repaired = repaired;
    return 1;
}

/* hs_decode for frame n of a series. */
static int hm_decode(struct hs_session *s, unsigned f, struct hm_series *m, unsigned n)
{
    struct hs_frame *fr = &s->frame[f];
    if (!hm_frame(m, n)) return 0;
    const struct cr2_photo *p = &m->photo;
    if (!f)
    {
        uint64_t sum = 0, square = 0, k = 0;
        for (unsigned y = p->y; y < p->y + p->height; y++)
            for (unsigned x = HS_MARGIN; x < p->x - HS_BORDER; x++, k++)
            {
                const uint64_t v = m->row[y * m->width + x];
                sum += v;
                square += v * v;
            }
        m->photo.white = hm_white(m);
        m->read16 = (square * k - sum * sum) / k * 16 / k;
        if (!m->read16) m->read16 = 1;
        m->gain = hm_shot_gain(m, m->read16 / 16.0, p->iso * 9626u / 1000u);
        s->burst.width = p->width;
        s->burst.height = p->height;
        s->burst.black = m->black;
        s->burst.white = p->white;
        s->burst.read_var = m->read16;
        s->burst.shot_gain = m->gain;
        s->raw_height = m->height;
        s->full_slices = s->slice_width = 0;
        s->last_slice = m->width;
    }
    if (!hm_repair(m)) return 0;
    fr->photo = *p;
    fr->black = m->black;
    fr->rows = 0;
    s->photo = &fr->photo;
    s->spill = fr->spill;
    s->filled = 0;
    for (unsigned y = 0; y < m->height; y++)
        if (!hs_span(s, 0, y, m->row + y * m->width, m->width)) return 0;
    return hs_flush(s);
}

#endif
