/* EOS R rawlv_r.c (efb84363a) inspired the cell map and RGB histogram.
 * Sample only while the recorder owns a complete input slot. */
#ifndef FHD_METER_H
#define FHD_METER_H
#include <stdint.h>
#include "fhd_exposure.h"
#include "meter_packed.h"

enum { METER_WAVE = 3, METER_PREVIEW, METER_PARADE, METER_BANDS,
       METER_LEFT, METER_CENTER, METER_RIGHT, METER_FULL_ZEBRA, METER_FULL_COLOR, METER_FULL_PEAK };
enum { METER_W = 48, METER_H = 27, METER_BINS = 32, METER_CLIP = 16300 };
struct fhd_meter {
    const struct scope_image *scope;
    uint16_t bins[3][METER_BINS];
    uint16_t clipped[3];
    uint8_t cells[METER_H][METER_W];
    uint32_t tick;
    int valid;
    int guide;
    union {
        struct meter_exposure exposure;
        struct { unsigned r,g,b,clips; } spot;
    };
    unsigned nominal_bits;
    /* Mutually exclusive Guide and thumbnail statistics. Keep the
     * recorder mailbox and the exported meter record the same size. */
    union { unsigned flat_peak; unsigned clipped_quads; };
};

static inline int meter_fresh(const struct fhd_meter *m, uint32_t now)
{
    return m->valid && now - m->tick < 750000;
}

/* Three 16-column waveforms. A column can receive 324 hits.
 * Saturate density in place, just as the 70D luma scope does. */
static inline void meter_trace(struct fhd_meter *m, unsigned col, unsigned value)
{
    unsigned row = METER_H-1 - ((value*METER_H) >> 14);
    uint8_t *cell = &m->cells[row][col];
    if (*cell < 255) (*cell)++;
}

/* M10 preview and clipping stripes. Each byte stores a seven-bit
 * mean green code plus a flag for any clipped sample in the cell. */
/* Each quad increments exactly one red bin. Use the published
 * histogram so the UI need not know which recorder produced it. */
static inline unsigned meter_preview_count(const struct fhd_meter *m)
{
    unsigned total=0;
    for (unsigned i=0; i<METER_BINS; i++) total+=m->bins[0][i];
    return total;
}

static inline unsigned meter_clip100(unsigned quads, unsigned total)
{
    return total ? (quads*10000 + total/2)/total : 0;
}

static inline uint8_t meter_preview_ink(unsigned cell, int bands)
{
    unsigned code = cell & 127;
    if (!bands) return 38 + code*41/127;
    /* Linear code bands below 1/8, 1/4, 1/2 and 3/4 full scale. */
    return code < 16 ? 11 : code < 32 ? 5 : code < 64 ? 6 : code < 96 ? 15 : 14;
}

#include "full_scope.h"

/* The packed LJ path has an 8 ms scan budget. Preserve all four
 * quads inside each spot cell. Preview density follows its histogram. */
static inline int meter_sparse_mode(int guide)
{
    return guide==1 || guide==2 || guide==METER_WAVE || guide==METER_PARADE ||
           guide==METER_PREVIEW || guide==METER_BANDS ||
           (guide>=METER_LEFT && guide<=METER_RIGHT);
}

/* RGB samples one quad per cell. Guide samples four, using two aligned
 * reads per quad. Ignore the top 18 rows. Clip on any, mark low if all.
 * Keep both greens for clip detection. A linear histogram uses their mean. */
static inline int meter_scan_budget(struct fhd_meter *m, const volatile uint32_t *frame,
                               uint32_t tick, uint32_t (*clock_us)(void), int guide,
                               const struct meter_raster *v, unsigned *stride)
{
    m->valid = 0;
    m->guide = guide;
    m->flat_peak = 0;
    m->nominal_bits = v ? v->precision : 0;
    m->exposure = (struct meter_exposure){ .room10 = ROOM_UNKNOWN };
    uint32_t start = clock_us();
    if (!frame || ((uintptr_t)frame & 3) || start - tick >= 100000)
        return 0;
    if (v && !meter_geometry(v)) return 0;
    unsigned clip = v ? METER_CLIP & ~((1u << (14-v->precision))-1) : METER_CLIP;
    if (guide>=METER_FULL_ZEBRA && guide<=METER_FULL_PEAK)
    {
        /* The single-slot delivery mailbox prevents a second publication
         * until the consumer has taken the previous pointer. */
        static struct scope_image images[2];
        static unsigned bank;
        struct scope_image *target=&images[bank&1];
        if (!scope_sample(target,frame,v,guide,clip,start,clock_us,stride ? *stride : 1))
        {
            if (stride && *stride<4) *stride *= 2;
            return 0;
        }
        m->scope=target;
        bank++;
        m->tick=tick;
        m->valid=1;
        return 1;
    }
    unsigned top[4][METER_TOP] = {{0}};
    struct meter_exposure *e = &m->exposure;
    /* 70D zebra.c waveform_add_pixel, adapted to horizontal RAW position
     * and mean green code. Reuse the clip map storage and the Guide grid.
     * At most 27*4 hits per column, so an 8-bit cell cannot wrap. */
    int preview = guide == METER_PREVIEW || guide == METER_BANDS;
    /* 70D RAW spotmeter, using 4 by 3 existing cells (48 quads).
     * Coordinates are relative to the selected recording window. */
    int spot = guide>=METER_LEFT && guide<=METER_RIGHT;
    unsigned spot_x = spot ? 10+(guide-METER_LEFT)*12 : 0;
    if (spot) m->spot.r=m->spot.g=m->spot.b=m->spot.clips=0;
    int wave = guide == METER_WAVE || guide == METER_PARADE;
    if (wave)
        for (unsigned y = 0; y < METER_H; y++)
            for (unsigned x = 0; x < METER_W; x++)
                m->cells[y][x] = 0;
    int calibrated = guide && !spot && !wave && !preview && (v || meter_black(e, frame+912));
    unsigned maximum = 0, ties = 0;
    unsigned columns[2*METER_W];
    unsigned scale = guide ? 2 : 1;
    int sparse = v && v->bits==14 && stride && *stride==2 && meter_sparse_mode(guide);
    if (sparse && !spot) scale=1;
    if (v)
    {
        /* Nominal 512/4095 or 2048/16383. No optical-black claim for
         * packed crops. Mark the lowest 1/256 of usable signal. */
        if (!spot) e->black = 2048;
        unsigned group = v->bits == 12 ? 4 : 8;
        unsigned words = group*v->bits/16;
        for (unsigned x = 0; x < METER_W*scale; x++)
            columns[x] = (v->x/group + (2*x+1)*(v->width/group)/(2*METER_W*scale))*words;
    }
    unsigned low10 = spot ? 0 : e->black*10 + (v ? (clip-e->black)*10/256 : 2*e->sigma10+10);
    for (unsigned c = 0; c < 3; c++)
    {
        m->clipped[c] = 0;
        for (unsigned b = 0; b < METER_BINS; b++)
            m->bins[c][b] = 0;
    }
    for (unsigned j = 0; j < METER_H; j++)
    {
        unsigned y = 18 + 28*j;
        unsigned lines[2];
        if (v)
            for (unsigned k = 0; k < scale; k++)
                lines[k] = (v->y + 2*((2*(j*scale+k)+1)*(v->height/2)/(2*METER_H*scale))) * (v->pitch/2);
        for (unsigned i = 0; i < METER_W; i++)
        {
            unsigned flags = 0, low = calibrated, green_sum = 0;
            int inside = spot && j>=12 && j<15 && i>=spot_x && i<spot_x+4;
            unsigned samples = sparse && spot && !inside ? 1 : scale*scale;
            for (unsigned q = 0; q < samples; q++)
            {
                unsigned r,g1,g2,b;
                if (v)
                {
                    const volatile uint16_t *p = (const volatile uint16_t *)frame;
                    meter_quad(p + lines[q/2] + columns[i*scale+(q&1)],v,&r,&g1,&g2,&b);
                }
                else
                {
                    unsigned dy = guide ? (q < 2 ? 6 : 20) : 14;
                    unsigned dx = guide ? (q & 1 ? 14 : 4) : 9;
                    unsigned p = (y+dy) * 912 + i * 19 + dx;
                    uint32_t rg = frame[p], gb = frame[p + 912];
                    r = rg & 65535; g1 = rg >> 16; g2 = gb & 65535; b = gb >> 16;
                    if ((r | g1 | g2 | b) > 16383) return 0;
                }
                if (inside)
                {
                    m->spot.r+=r;
                    m->spot.g+=g1+g2;
                    m->spot.b+=b;
                    m->spot.clips+=r>=clip || g1>=clip || g2>=clip || b>=clip;
                }
                if (preview)
                {
                    green_sum += g1 + g2;
                    if (r >= clip || g1 >= clip || g2 >= clip || b >= clip)
                        m->clipped_quads++;
                }
                else if (guide == METER_PARADE)
                {
                    unsigned col = i/3;
                    meter_trace(m,col,r);
                    meter_trace(m,col+16,(g1+g2)/2);
                    meter_trace(m,col+32,b);
                }
                else if (wave)
                {
                    unsigned row = METER_H-1 - (((g1+g2)*METER_H) >> 15);
                    m->cells[row][i]++;
                }
                m->bins[0][r >> 9]++;
                m->bins[1][(g1 + g2) >> 10]++;
                m->bins[2][b >> 9]++;
                if (r >= clip) flags |= 1;
                if (g1 >= clip || g2 >= clip) flags |= 2;
                if (b >= clip) flags |= 4;
                if (calibrated)
                {
                    if (v && v->bits == 12)
                    {
                        unsigned a = r > b ? r : b, z = g1 > g2 ? g1 : g2;
                        unsigned peak = a > z ? a : z;
                        if (peak > maximum) { maximum = peak; ties = 0; }
                        if (peak == maximum) ties++;
                    }
                    meter_top(top[0],r);
                    meter_top(top[1],g1);
                    meter_top(top[2],g2);
                    meter_top(top[3],b);
                    if ((r+g1+g2+b)*10 >= 4*low10)
                        low = 0;
                }
            }
            for (unsigned c = 0; c < 3; c++)
                m->clipped[c] += (flags >> c) & 1;
            if (!flags && low)
            {
                flags = 8;
                e->low++;
            }
            if (preview) m->cells[j][i] = (green_sum >> (scale==1 ? 8 : 10)) | (flags ? 128 : 0);
            else if (!wave) m->cells[j][i] = flags;
        }
        if (clock_us() - start >= 8000)
            return 0;
    }
    if (spot)
    {
        m->spot.r=(m->spot.r+24)/48;
        m->spot.g=(m->spot.g+48)/96;
        m->spot.b=(m->spot.b+24)/48;
    }
    if (calibrated)
    {
        /* Trim floor(0.1% of 1296 or 5184) per channel. */
        unsigned high = 0, rank = METER_TOP-1;
        if (guide==2) rank -= (scale*scale*METER_W*METER_H)/1000;
        for (unsigned c = 0; c < 4; c++)
            if (top[c][rank] > high) high = top[c][rank];
        /* A plateau below nominal white can indicate earlier saturation.
         * Suppress EV when >1% of quads share a high maximum. */
        if (ties > (scale*scale*METER_W*METER_H)/100 && maximum >= 3*clip/4 && maximum < clip)
            m->flat_peak = maximum >> 2;
        else if (!v || high*10 >= low10)
            e->room10 = meter_room(e->black,e->sigma10,high,clip);
    }
    m->tick = tick;
    m->valid = 1;
    return 1;
}
static inline int meter_scan(struct fhd_meter *m, const volatile uint32_t *frame,
                             uint32_t tick, uint32_t (*clock_us)(void), int guide,
                             const struct meter_raster *v)
{
    return meter_scan_budget(m,frame,tick,clock_us,guide,v,0);
}

static inline int meter_read(struct fhd_meter *m, const volatile uint32_t *frame,
                             uint32_t tick, uint32_t (*clock_us)(void), int guide)
{
    return meter_scan(m,frame,tick,clock_us,guide,0);
}

static inline int meter_sample(struct fhd_meter *m, const volatile uint32_t *frame,
                               uint32_t tick, uint32_t (*clock_us)(void))
{
    return meter_read(m,frame,tick,clock_us,0);
}
#endif
