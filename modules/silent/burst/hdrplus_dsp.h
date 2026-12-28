/* Two samples at a time with the ARMv7-R DSP instructions, for the inner
 * loops of the merge. The plain C versions give the same results. */
#ifndef HDRPLUS_DSP_H
#define HDRPLUS_DSP_H

#include <stdint.h>
#include <string.h>

#if defined(__arm__) && defined(__ARM_ARCH) && __ARM_ARCH >= 6 && defined(__ARM_FEATURE_DSP)
#define HD_ARM 1
#else
#define HD_ARM 0
#endif

typedef uint32_t __attribute__((may_alias)) hd_pair;    /* two samples, first one low */

static inline const hd_pair *hd_pairs(const uint16_t *p) { return (const hd_pair *)(const void *)p; }

/* Eight words at a time: card buffers are not cached, so every load there is a
 * trip to memory. out may overlap in from below. */
static inline void hd_copy(void *out, const void *in, unsigned bytes)
{
#if HD_ARM
    if (!(((uintptr_t)out | (uintptr_t)in) & 3) && bytes >= 32)
    {
        const unsigned rest = bytes & 31;
        bytes -= rest;
        asm volatile ("1: ldmia %[in]!, {r3-r10}\n\t"
                      "subs  %[n], %[n], #32\n\t"
                      "stmia %[out]!, {r3-r10}\n\t"
                      "bne   1b"
                      : [out] "+r" (out), [in] "+r" (in), [n] "+r" (bytes)
                      : : "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "cc", "memory");
        bytes = rest;
    }
#endif
    if (bytes)
        memmove(out, in, bytes);
}

/* n times 32 bytes, word aligned */
static inline void hd_lines(void *out, const void *in, unsigned n)
{
#if HD_ARM
    asm volatile ("1: ldmia %[in]!, {r3-r10}\n\t"
                  "subs  %[n], %[n], #1\n\t"
                  "stmia %[out]!, {r3-r10}\n\t"
                  "bne   1b"
                  : [out] "+r" (out), [in] "+r" (in), [n] "+r" (n)
                  : : "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "cc", "memory");
#else
    memcpy(out, in, 32 * n);
#endif
}

/* (a + b) / 2 rounded down, unsigned halves */
static inline uint32_t hd_mean2(uint32_t a, uint32_t b)
{
#if HD_ARM
    asm ("uhadd16 %0, %0, %1" : "+r" (a) : "r" (b));
    return a;
#else
    return (a & b) + (((a ^ b) & 0xfffefffeu) >> 1);
#endif
}

/* (a - b) / 2 rounded down, for unsigned halves. Signed results. */
static inline uint32_t hd_half_less2(uint32_t a, uint32_t b)
{
#if HD_ARM
    asm ("uhsub16 %0, %0, %1" : "+r" (a) : "r" (b));
    return a;
#else
    const int lo = (int)(a & 0xffff) - (int)(b & 0xffff), hi = (int)(a >> 16) - (int)(b >> 16);
    return (uint32_t)(uint16_t)(lo >> 1) | (uint32_t)(uint16_t)(hi >> 1) << 16;
#endif
}

/* Starts loading the cache line at p, for use a little later. */
static inline void hd_ahead(const void *p)
{
#if HD_ARM
    asm volatile ("pld [%0]" : : "r" (p));
#else
    (void)p;
#endif
}

/* sum + |a0 - b0| + |a1 - b1|, unsigned samples */
static inline uint32_t hd_sad(uint32_t sum, uint32_t a, uint32_t b)
{
#if HD_ARM
    uint32_t t;
    asm ("uqsub16 %1, %2, %3\n\t"
         "uqsub16 %3, %3, %2\n\t"
         "orr     %1, %1, %3\n\t"
         "uxtah   %0, %0, %1\n\t"
         "add     %0, %0, %1, lsr #16" : "+r" (sum), "=&r" (t), "+r" (a), "+r" (b));
    return sum;
#else
    const uint32_t a0 = a & 0xffff, b0 = b & 0xffff, a1 = a >> 16, b1 = b >> 16;
    return sum + (a0 > b0 ? a0 - b0 : b0 - a0) + (a1 > b1 ? a1 - b1 : b1 - a1);
#endif
}

static inline int hd_saturate(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* (v >> 1) limited to 13 bits signed */
static inline int hd_half13(int v)
{
#if HD_ARM
    asm ("ssat %0, #13, %0, asr #1" : "+r" (v) : : "cc");
    return v;
#else
    return hd_saturate(v >> 1, -4096, 4095);
#endif
}

static inline uint32_t hd_u16(int v)
{
#if HD_ARM
    asm ("usat %0, #16, %0" : "+r" (v) : : "cc");
    return v;
#else
    return hd_saturate(v, 0, 65535);
#endif
}

static inline uint32_t hd_pack(uint32_t lo, uint32_t hi)
{
#if HD_ARM
    asm ("pkhbt %0, %0, %1, lsl #16" : "+r" (lo) : "r" (hi));
    return lo;
#else
    return (lo & 0xffff) | hi << 16;
#endif
}

/* a.lo * m.lo + a.hi * m.hi + b * n.lo, or n.hi, signed: never below 0,
 * and in 17 bits, after >> 12 */
static inline uint32_t hd_mix_lo(uint32_t a, uint32_t m, int b, uint32_t n)
{
#if HD_ARM
    uint32_t t;
    asm ("smuad  %0, %1, %2\n\t"
         "smlabb %0, %3, %4, %0\n\t"
         "usat   %0, #17, %0, asr #12" : "=&r" (t) : "r" (a), "r" (m), "r" (b), "r" (n) : "cc");
    return t;
#else
    return hd_saturate(((int16_t)a * (int16_t)m + (int16_t)(a >> 16) * (int16_t)(m >> 16) +
                        b * (int16_t)n) >> 12, 0, 131071);
#endif
}

static inline uint32_t hd_mix_hi(uint32_t a, uint32_t m, int b, uint32_t n)
{
#if HD_ARM
    uint32_t t;
    asm ("smuad  %0, %1, %2\n\t"
         "smlabt %0, %3, %4, %0\n\t"
         "usat   %0, #17, %0, asr #12" : "=&r" (t) : "r" (a), "r" (m), "r" (b), "r" (n) : "cc");
    return t;
#else
    return hd_mix_lo(a, m, b, n >> 16);
#endif
}

/* t * boost >> 12, for t from hd_mix and boost up to 2^20 given as boost << 7 */
static inline uint32_t hd_boost(uint32_t t, uint32_t boost7)
{
#if HD_ARM
    asm ("lsl   %0, %0, #13\n\t"
         "smmul %0, %0, %1" : "+r" (t) : "r" (boost7));
    return t;
#else
    return (uint64_t)(t << 13) * boost7 >> 32;
#endif
}

/* sum + lo(x)^2 + hi(x)^2, signed halves */
static inline uint32_t hd_squares(uint32_t sum, uint32_t x)
{
#if HD_ARM
    asm ("smlad %0, %1, %1, %0" : "+r" (sum) : "r" (x) : "cc");
    return sum;
#else
    const int a = (int16_t)x, b = (int16_t)(x >> 16);
    return sum + (uint32_t)(a * a) + (uint32_t)(b * b);
#endif
}

/* low(a) * low(b) + c and high(a) * high(b) + c, signed */
static inline int hd_mla_lo(uint32_t a, uint32_t b, int c)
{
#if HD_ARM
    asm ("smlabb %0, %1, %2, %0" : "+r" (c) : "r" (a), "r" (b) : "cc");
    return c;
#else
    return (int16_t)a * (int16_t)b + c;
#endif
}

static inline int hd_mla_hi(uint32_t a, uint32_t b, int c)
{
#if HD_ARM
    asm ("smlatt %0, %1, %2, %0" : "+r" (c) : "r" (a), "r" (b) : "cc");
    return c;
#else
    return (int16_t)(a >> 16) * (int16_t)(b >> 16) + c;
#endif
}

/* Two halves at once, wrapping. */
static inline uint32_t hd_add2(uint32_t a, uint32_t b)
{
#if HD_ARM
    asm ("uadd16 %0, %0, %1" : "+r" (a) : "r" (b) : "cc");
    return a;
#else
    return ((a + (b & 0xffff)) & 0xffff) | ((a & 0xffff0000u) + (b & 0xffff0000u));
#endif
}

static inline uint32_t hd_sub2(uint32_t a, uint32_t b)
{
#if HD_ARM
    asm ("usub16 %0, %0, %1" : "+r" (a) : "r" (b) : "cc");
    return a;
#else
    return ((a - (b & 0xffff)) & 0xffff) | ((a & 0xffff0000u) - (b & 0xffff0000u));
#endif
}

/* Two unsigned halves at once, stopping at 0. */
static inline uint32_t hd_less2(uint32_t a, uint32_t b)
{
#if HD_ARM
    asm ("uqsub16 %0, %0, %1" : "+r" (a) : "r" (b));
    return a;
#else
    const uint32_t lo = (a & 0xffff) > (b & 0xffff) ? (a & 0xffff) - (b & 0xffff) : 0;
    const uint32_t hi = a >> 16 > b >> 16 ? (a >> 16) - (b >> 16) : 0;
    return lo | hi << 16;
#endif
}

/* Two signed halves at once, those below 0 become 0. */
static inline uint32_t hd_above2(uint32_t a)
{
#if HD_ARM
    asm ("usat16 %0, #15, %0" : "+r" (a) : : "cc");
    return a;
#else
    return (a & 0x8000 ? 0 : a & 0xffff) | (a >> 31 ? 0 : a & 0xffff0000u);
#endif
}

/* For each half: a >= b ? yes : no, unsigned. */
static inline uint32_t hd_pick2(uint32_t a, uint32_t b, uint32_t yes, uint32_t no)
{
#if HD_ARM
    asm ("usub16 %0, %0, %1\n\t"
         "sel    %0, %2, %3" : "+&r" (a) : "r" (b), "r" (yes), "r" (no) : "cc");
    return a;
#else
    return ((a & 0xffff) >= (b & 0xffff) ? yes & 0xffff : no & 0xffff) |
           (a >> 16 >= b >> 16 ? yes & 0xffff0000u : no & 0xffff0000u);
#endif
}

/* How far d goes above a, summed over HD_EXCESS words of two samples. Both
 * are word aligned. */
enum { HD_EXCESS = 17 };

static inline uint32_t hd_excess_row(const uint32_t *a, const hd_pair *d)
{
    uint32_t sum = 0;
#if HD_ARM
#define THREE \
        "ldmia   %[a]!, {r3, r4, r5}\n\t" \
        "ldmia   %[d]!, {r6, r8, r10}\n\t" \
        "uqsub16 r6, r6, r3\n\t" \
        "uqsub16 r8, r8, r4\n\t" \
        "uxtah   %[sum], %[sum], r6\n\t" \
        "add     %[sum], %[sum], r6, lsr #16\n\t" \
        "uqsub16 r10, r10, r5\n\t" \
        "uxtah   %[sum], %[sum], r8\n\t" \
        "add     %[sum], %[sum], r8, lsr #16\n\t" \
        "uxtah   %[sum], %[sum], r10\n\t" \
        "add     %[sum], %[sum], r10, lsr #16\n\t"
    asm volatile (
        THREE THREE THREE THREE THREE
        "ldmia   %[a]!, {r3, r4}\n\t"
        "ldmia   %[d]!, {r6, r8}\n\t"
        "uqsub16 r6, r6, r3\n\t"
        "uqsub16 r8, r8, r4\n\t"
        "uxtah   %[sum], %[sum], r6\n\t"
        "add     %[sum], %[sum], r6, lsr #16\n\t"
        "uxtah   %[sum], %[sum], r8\n\t"
        "add     %[sum], %[sum], r8, lsr #16"
        : [a] "+r" (a), [d] "+r" (d), [sum] "+r" (sum)
        : : "r3", "r4", "r5", "r6", "r8", "r10", "cc", "memory");
#undef THREE
#else
    for (unsigned i = 0; i < HD_EXCESS; i++)
    {
        const uint32_t e = hd_less2(d[i], a[i]);
        sum += (e & 0xffff) + (e >> 16);
    }
#endif
    return sum;
}

/* Sums of differences over 4x4 blocks along a line. a is word aligned. */
static inline void hd_sad_blocks(const uint16_t *a, const uint16_t *b, unsigned width,
                                 unsigned blocks, uint32_t *out)
{
    const unsigned odd = (uintptr_t)b & 2;
    for (; blocks; blocks--, a += 4, b += 4)
    {
        const uint16_t *p = a, *q = b;
        uint32_t sum = 0;
        for (unsigned y = 0; y < 4; y++, p += width, q += width)
        {
            uint32_t q0, q1;
            if (odd)
            {
                const hd_pair *r = hd_pairs(q - 1);
                const uint32_t middle = r[1];
                q0 = r[0] >> 16 | middle << 16;
                q1 = middle >> 16 | r[2] << 16;
            }
            else
            {
                q0 = hd_pairs(q)[0];
                q1 = hd_pairs(q)[1];
            }
            sum = hd_sad(sum, hd_pairs(p)[0], q0);
            sum = hd_sad(sum, hd_pairs(p)[1], q1);
        }
        *out++ = sum;
    }
}

static inline uint32_t hd_swap(uint32_t a) { return a >> 16 | a << 16; }

/* sum + a.lo * b.lo + a.hi * b.hi, signed halves */
static inline int hd_dual(int sum, uint32_t a, uint32_t b)
{
#if HD_ARM
    asm ("smlad %0, %1, %2, %0" : "+r" (sum) : "r" (a), "r" (b) : "cc");
    return sum;
#else
    return sum + (int16_t)a * (int16_t)b + (int16_t)(a >> 16) * (int16_t)(b >> 16);
#endif
}

/* Sums the differences to the middle one of 25 pairs of signed values, spaced
 * 2 apart from p on, skipping pairs where either value differs by more than
 * limit. stride is the distance of two rows. Sums come back as halves. */
enum { HD_NEAR_MOST = 32767 / 25 };

static inline uint32_t hd_near_sum(const uint32_t *p, unsigned stride, unsigned limit)
{
    const uint32_t reach = limit * 0x10001u, twice = 2 * reach;
    const uint32_t from = hd_sub2(p[2 * stride + 4], reach);
    uint32_t sum = 0;           /* each half up to 50 * limit */
    for (unsigned j = 0; j < 5; j++, p += stride)
    {
#if HD_ARM
#define NEAR(i) do { uint32_t d = p[i], t; \
        asm ("usub16  %[d], %[d], %[f]\n\t"          /* 0..2 * limit when near */ \
             "uqsub16 %[t], %[d], %[w]\n\t" \
             "cmp     %[t], #0\n\t" \
             "movne   %[d], %[l]\n\t"                /* counts as no difference */ \
             "add     %[s], %[s], %[d]" : [s] "+r" (sum), [d] "+r" (d), [t] "=&r" (t) \
             : [f] "r" (from), [w] "r" (twice), [l] "r" (reach) : "cc"); } while (0)
#else
#define NEAR(i) do { const uint32_t d = hd_sub2(p[i], from); \
        sum += hd_less2(d, twice) ? reach : d; } while (0)
#endif
        NEAR(0); NEAR(2); NEAR(4); NEAR(6); NEAR(8);
#undef NEAR
    }
    return hd_sub2(sum, 25 * reach);
}

/* Rounded average of an area of the reference, times 4, and n donors, whose
 * rows are 32 long. inverse is 2^32 / (n + 1), rounded up. All word aligned,
 * and side is 32 at most. */
static inline void hd_average(const uint16_t *ref, unsigned width, const uint16_t *const *val, unsigned n,
                              uint32_t inverse, uint16_t *out, unsigned stride, unsigned side, unsigned rows)
{
    enum { SIDE = 32 };
    for (unsigned j = 0; j < rows; j++, ref += width, out += stride)
    {
        const hd_pair *r = hd_pairs(ref);
        hd_pair *to = (hd_pair *)(void *)out;
        if (!n)
        {
            for (unsigned i = 0; i < side / 2; i++) to[i] = r[i] << 2;
            continue;
        }
        const hd_pair *a = hd_pairs(val[0] + j * SIDE);
        if (n == 1)
        {
            for (unsigned i = 0; i < side / 2; i++)
                to[i] = (a[i] >> 1 & 0x7fff7fff) + (a[i] & 0x00010001) + (r[i] << 1);
            continue;
        }
        const hd_pair *b = hd_pairs(val[1] + j * SIDE), *c = hd_pairs(val[2 % n] + j * SIDE);
        if (n == 3)
        {
            for (unsigned i = 0; i < side / 2; i++)
            {
                const uint32_t x = a[i], y = b[i], z = c[i];
                to[i] = (x >> 2 & 0x3fff3fff) + (y >> 2 & 0x3fff3fff) + (z >> 2 & 0x3fff3fff) + r[i] +
                        (((x & 0x00030003) + (y & 0x00030003) + (z & 0x00030003) + 0x00020002) >> 2 & 0x00030003);
            }
            continue;
        }
        uint32_t sum[SIDE];
        for (unsigned i = 0; i < side / 2; i++)
        {
            sum[2 * i] = ((r[i] & 0xffff) << 2) + (n + 1) / 2 + (a[i] & 0xffff) + (b[i] & 0xffff);
            sum[2 * i + 1] = (r[i] >> 16 << 2) + (n + 1) / 2 + (a[i] >> 16) + (b[i] >> 16);
        }
        for (unsigned k = 2; k < n; k++)
        {
            c = hd_pairs(val[k] + j * SIDE);
            for (unsigned i = 0; i < side / 2; i++)
            {
                sum[2 * i] += c[i] & 0xffff;
                sum[2 * i + 1] += c[i] >> 16;
            }
        }
        for (unsigned i = 0; i < side; i++)
            out[i] = (uint32_t)((uint64_t)sum[i] * inverse >> 32);
    }
}

/* A row where one tile (p) ends and the next (q) starts: weighted across by the
 * rising window, then by wy. */
static inline void hd_blend_store(const uint16_t *p, const uint16_t *q, const uint8_t *window,
                                  unsigned wy, uint32_t *carry)
{
    for (unsigned i = 0; i < 32; i++)
        carry[i] = (p[i] * (64u - window[i]) + q[i] * (uint32_t)window[i]) * wy;
}

/* The same onto the carry of the line of tiles above, rounded. */
static inline void hd_blend_finish(const uint16_t *p, const uint16_t *q, const uint8_t *window,
                                   unsigned wy, const uint32_t *carry, uint16_t *out)
{
    for (unsigned i = 0; i < 32; i++)
        out[i] = (carry[i] + 2048 + (p[i] * (64u - window[i]) + q[i] * (uint32_t)window[i]) * wy) >> 12;
}

/* Donor samples of one 8x8 cell in reference light, times 4, and the sum of
 * their squared differences to the reference. light holds two colours' gains
 * and offsets for even, then odd rows. total gets the sums of the donor
 * samples. No result may leave 16 bits. */
static inline uint32_t hd_scan_cell(const uint16_t *ref, const uint16_t *donor, unsigned width,
                                    const int light[2][3], uint16_t *val, unsigned stride, int total[4])
{
    const uint32_t ones = 0x00010001;
    uint32_t square = 0, odd = 0;
    for (unsigned half = 0; half < 2; half++)
    {
        const uint32_t gain = light[half][0];
        const int k0 = light[half][1], k1 = light[half][2];
        int t0 = 0, t1 = 0;
        const hd_pair *p = hd_pairs(ref + half * width), *q = hd_pairs(donor + half * width);
        hd_pair *v = (hd_pair *)(void *)(val + half * stride);
        for (unsigned j = 0; j < 4; j++, p += width, q += width, v += stride)
        {
#if HD_ARM
#define PAIR(i) do { uint32_t d0, d1, x = p[i]; const uint32_t s = q[i]; \
            asm ("smlabb  %[d0], %[s], %[g], %[k0]\n\t" \
                 "smlatt  %[d1], %[s], %[g], %[k1]\n\t" \
                 "lsl     %[x], %[x], #2\n\t" \
                 "lsr     %[d0], %[d0], #10\n\t" \
                 "pkhbt   %[d0], %[d0], %[d1], lsl #6\n\t" \
                 "uhsub16 %[x], %[d0], %[x]\n\t"         /* half the difference */ \
                 "ssat16  %[x], #13, %[x]\n\t" \
                 "uxtah   %[t0], %[t0], %[d0]\n\t" \
                 "add     %[t1], %[t1], %[d0], lsr #16\n\t" \
                 "smlad   %[sq], %[x], %[x], %[sq]\n\t" \
                 "and     %[x], %[x], %[one]\n\t" \
                 "add     %[odd], %[odd], %[x]" \
                 : [d0] "=&r" (d0), [d1] "=&r" (d1), [x] "+r" (x), [t0] "+r" (t0), [t1] "+r" (t1), \
                   [sq] "+r" (square), [odd] "+r" (odd) \
                 : [s] "r" (s), [g] "r" (gain), [k0] "r" (k0), [k1] "r" (k1), [one] "r" (ones) : "cc"); \
            v[i] = d0; } while (0)
#else
#define PAIR(i) do { const uint32_t s = q[i], r = p[i]; \
            const int d0 = hd_mla_lo(s, gain, k0) >> 10, d1 = hd_mla_hi(s, gain, k1) >> 10; \
            const int x0 = hd_half13(d0 - (int)(r & 0xffff) * 4), x1 = hd_half13(d1 - (int)(r >> 16) * 4); \
            t0 += d0; t1 += d1; \
            square += (uint32_t)(x0 * x0) + (uint32_t)(x1 * x1); \
            odd += hd_pack(x0, x1) & ones; \
            v[i] = hd_pack(d0, d1); } while (0)
#endif
            PAIR(0); PAIR(1); PAIR(2); PAIR(3);
#undef PAIR
        }
        total[2 * half] = t0;
        total[2 * half + 1] = t1;
    }
    /* The sum of x * x / 4, each rounded down. */
    return (square - (odd & 0xffff) - (odd >> 16)) >> 2;
}

/* 32 samples times by */
static inline void hd_scale_row(const uint16_t *in, uint32_t by, uint32_t *out)
{
    for (unsigned i = 0; i < 32; i++) out[i] = in[i] * by;
}

#if HD_ARM
/* The common case of the CR2 decoder: codes in the short table, no stuffed
 * bytes. Decodes pairs of samples until done, or until one needs the careful
 * way. Every sample adds to the one four before it. */
struct hd_run
{
    uint32_t bits;
    int held;
    const uint8_t *in, *last;           /* two bytes may be read up to last */
    const uint32_t *even, *odd;         /* tables by the next 10 bits */
    uint32_t seen;                      /* all values, or-ed */
    uint16_t *out, *end;
};

void hdrplus_decode_run(struct hd_run *run);

/* A hardware-only user needs the CR2 header reader, not a second global
 * definition of the software decoder in a different ML module. */
#ifndef HD_SKIP_DECODE_ASM

/* r0 bits, r1 held, r2 in, r3 last, r4 even, r5 odd, r6 seen, r7 out, r8 end
 * A table entry is used << 16 | 32 - length << 8 | code length. An unknown
 * code has 255 used, more than there ever are. */
asm (
    ".pushsection .text\n\t"
    ".arm\n\t"
    ".balign 32\n\t"
    ".global hdrplus_decode_run\n\t"
    ".type hdrplus_decode_run, %function\n\t"
    ".macro hd_sample table\n\t"
    "cmp     r1, #16\n\t"
    "bgt     1f\n\t"
    "cmp     r2, r3\n\t"
    "bhi     1f\n\t"
    "ldrb    r9, [r2]\n\t"
    "ldrb    r10, [r2, #1]\n\t"
    "cmp     r9, #255\n\t"
    "cmpne   r10, #255\n\t"
    "beq     1f\n\t"
    "orr     r9, r10, r9, lsl #8\n\t"
    "rsb     r10, r1, #16\n\t"
    "orr     r0, r0, r9, lsl r10\n\t"
    "add     r1, r1, #16\n\t"
    "add     r2, r2, #2\n\t"
    "1:\n\t"
    "lsr     r9, r0, #22\n\t"
    "ldr     r9, [\\table, r9, lsl #2]\n\t"
    "ldrh    r12, [r7, #-8]\n\t"
    "lsr     lr, r9, #16\n\t"
    "subs    r1, r1, lr\n\t"
    "blt     8f\n\t"
    "lsl     r10, r0, r9\n\t"             /* the difference, from the top */
    "lsl     r0, r0, lr\n\t"
    "mvn     r11, r10, asr #31\n\t"       /* top bit clear means negative */
    "eor     r10, r10, r11\n\t"
    "lsr     r9, r9, #8\n\t"
    "lsr     r10, r10, r9\n\t"
    "eor     r10, r10, r11\n\t"
    "sub     r10, r10, r11\n\t"
    "add     r12, r12, r10\n\t"
    "orr     r6, r6, r12\n\t"
    "strh    r12, [r7], #2\n\t"
    ".endm\n\t"
    "hdrplus_decode_run:\n\t"
    "push    {r0, r4-r11, lr}\n\t"
    "ldmia   r0, {r0-r8}\n\t"
    "2:\n\t"
    "hd_sample r4\n\t"
    "hd_sample r5\n\t"
    "cmp     r7, r8\n\t"
    "blo     2b\n\t"
    "b       9f\n\t"
    "8:\n\t"
    "add     r1, r1, lr\n\t"
    "9:\n\t"
    "pop     {r9}\n\t"
    "stmia   r9, {r0-r8}\n\t"
    "pop     {r4-r11, pc}\n\t"
    ".purgem hd_sample\n\t"
    ".size hdrplus_decode_run, . - hdrplus_decode_run\n\t"
    ".popsection");
#endif
#endif

#endif
