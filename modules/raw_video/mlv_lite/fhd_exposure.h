#ifndef FHD_EXPOSURE_H
#define FHD_EXPOSURE_H
#include <stdint.h>

/* EOS R efb84363a src/rawlv_r.c, rl_pass and ettr_stops_x100.
 * 5D4 uses optical black row 1, as in fhd_measure_black. Estimate
 * spatial scatter, not calibrated read noise. No exposure writes. */
struct meter_exposure {
    unsigned black, sigma10, low;
    int room10;
};

enum { ROOM_CLIPPED = -1, ROOM_UNKNOWN = -2 };

static inline unsigned meter_sqrt(uint32_t n)
{
    unsigned root = 0;
    for (unsigned bit = 32768; bit; bit >>= 1)
    {
        unsigned candidate = root | bit;
        if (candidate * candidate <= n) root = candidate;
    }
    return root;
}

static inline int meter_black(struct meter_exposure *e, const volatile uint32_t *row)
{
    unsigned sum = 0;
    uint64_t squares = 0;
    /* 64 pairs across row 1. Include both pixel phases. */
    for (unsigned i = 0; i < 64; i++)
    {
        unsigned pair = row[(2*i+1)*912/128];
        unsigned a = pair & 65535, b = pair >> 16;
        if ((a|b) > 16383) return 0;
        sum += a+b;
        squares += a*a+b*b;
    }
    unsigned mean = sum/128;
    uint64_t var100 = (128*squares - (uint64_t)sum*sum)*100 / (128*128);
    if (!mean || mean >= 8150 || !var100 || var100 > UINT32_MAX ||
        var100 >= (uint64_t)mean*mean*100)
        return 0;
    e->black = mean;
    e->sigma10 = meter_sqrt((uint32_t)var100);
    return 1;
}

/* 96 x 54 quads. For 0.1%, skip floor(5184/1000) per plane.
 * Keep the six largest, including ties, in ascending order. */
enum { METER_TOP = 6 };
static inline void meter_top(unsigned *top, unsigned v)
{
    if (v <= top[0]) return;
    unsigned i = 0;
    while (i+1 < METER_TOP && v > top[i+1])
    {
        top[i] = top[i+1];
        i++;
    }
    top[i] = v;
}

static inline int meter_room(unsigned black, unsigned sigma10, unsigned top, unsigned clip)
{
    if (top >= clip) return ROOM_CLIPPED;
    if (top <= black || (top-black)*10 <= 2*sigma10+10) return ROOM_UNKNOWN;
    unsigned signal = top-black, full = clip-black;
    int tenths = 0;
    while (signal*2 <= full) { signal *= 2; tenths += 10; }
    /* ceil(32768 * 2^(i/10)). Round headroom down to a tenth. */
    static const uint16_t factor[10] = {
        32768,35120,37641,40343,43238,46341,49668,53232,57053,61148
    };
    for (int i = 9; i > 0; i--)
        if (signal*factor[i] <= full*32768u) return tenths+i;
    return tenths;
}
/* ETTR advice only. Floor to whole third-stop clicks and keep 1/3 EV
 * reserve. Saturation gives no measurement of the lost highlights. */
static inline int meter_ettr_clicks(int room10)
{
    return room10<0 ? 0 : (room10*3)/10-1;
}
#endif
