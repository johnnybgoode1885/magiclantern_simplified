#include <stdio.h>
#include <stdlib.h>
#include "hdrplus_fast.h"
/* prints checksums; the ARM and host builds must print the same */
static uint32_t H;
static void h(const void *p, unsigned n)
{
    const uint8_t *b = p;
    while (n--)
        H = (H ^ *b++) * 16777619u;
}
static uint32_t R = 1;
static uint32_t r(void)
{
    R = R * 1664525 + 1013904223;
    return R >> 8 ^ R << 13;
}
static uint32_t in[7 * 40], out[8 * 41];
static uint16_t A[64 * 100], B[64 * 100], S[16 * 20 * 2], Q[HQ_WIDE * 16],
    o1[64], o2[16];
int main(void)
{
    for (int k = 0; k < 20; k++)
    {
        for (int i = 0; i < 280; i++)
            in[i] = r() << 8 ^ r();
        hq_unpack(in, 1 + k, out);
        h(out, sizeof out);
    }
    printf("unpack %08x\n", H);
    for (int k = 0; k < 20; k++)
    {
        for (int i = 0; i < 6400; i++)
            A[i] = r() << 2, B[i] = r() << 2;
        for (int i = 0; i < 16; i++)
            o2[i] = r() & 8191;
        hq_shrink_rows(A, B, 1 + k % 14, o1, o2);
        h(o1, 128);
        h(o2, 32);
    }
    printf("shrink %08x\n", H);
    for (int k = 0; k < 200; k++)
    {
        for (int i = 0; i < 6400; i++)
            A[i] = r() & 32767, B[i] = r() & (k & 1 ? 32767 : 0)
                                           ? r() & 32767
                                           : (A[i] & 32751) + (r() & 15);
        struct hq_tile t;
        unsigned p = k & 2 ? 10 : 12, rows = k & 4 ? 10 : 12;
        hq_tile(&t, A + 4, 64, p, rows);
        unsigned at = r() % 9;
        uint32_t most = k % 3 ? 0xffffffff : r() & 0xfffff,
                 c = hq_cost(&t, B + 4 + at, 64, p, rows, most);
        if (c > most)
            c = 1;
        h(&c, 4);
    }
    printf("apart %08x\n", H);
    for (int k = 0; k < 4000; k++)
    {
        static const uint8_t ns[] = {1, 2, 3, 5, 6, 7};
        unsigned n = ns[r() % 6];
        int lit = n > 3 || (r() & 64), clip = r() >> 7 & 1;
        struct hq_step s = {0};
        uint32_t off[16];
        int amp = 1 << r() % 14;
        for (int i = 0; i < 16; i++)
        {
            uint32_t e = r() % 200 - 100, f = r() % 200 - 100;
            off[i] = lit ? hd_pack(e, f) : 0;
        }
        for (int i = 0; i < 16 * HQ_WIDE; i++)
            Q[i] = r() % 13000 * 4;
        for (int i = 0; i < 16; i++)
            for (int x = 0; x < 32; x++)
                S[i * 32 + x] =
                    x < 16 ? hd_saturate((n > 4 ? n / 2. : n) *
                                                 (Q[i * HQ_WIDE + x] >> 2) +
                                             (int)(r() % amp) - amp / 2,
                                         0, 65535)
                           : r();
        uint32_t lim = r() & 3 ? 0x30000000 : r() & 0xfffffff, g0 = r() % 20000,
                 g1 = r() % 20000;
        s = (struct hq_step){
            .a = S,
            .q = Q,
            .pitch = 64,
            .limit = lim,
            .offset = off,
            .pairs = 8,
            .next = S,
            .next_q = Q,
            .wide = 2 * HQ_WIDE,
            .gain = {{lit ? (55536 + (int)g0) >> (n > 4) : 65536,
                      lit ? (55536 + (int)g1) >> (n > 4) : 65536},
                     {65536, 65536}}};
        if (lit)
        {
            s.gain[1][0] = s.gain[0][1];
            s.gain[1][1] = s.gain[0][0] + 77;
        }
        unsigned p = hq_step(&s, n, lit, clip);
        h(&p, 4);
        h(&s.dev, 4);
        if (clip && s.dev <= s.limit)
            h(&s.bright, 4);
        if (s.dev <= s.limit)
            h(s.bias, 16);
        h(S, sizeof S);
        s.pairs = p;
        hq_step(&s, 0, lit, 0);
        h(S, sizeof S);
        if (k % 1000 == 999)
            printf("step %d %08x\n", k, H);
    }

    for (int k = 0; k < 16000; k++)
    {
        int lit = k & 1, clip = k >> 1 & 1, half = k >> 2 & 1,
            amp = 1 << r() % 14;
        unsigned rows;
        struct hq_look t = {0};
        uint32_t off[8], val[128];
        for (int i = 0; i < 8; i++)
        {
            uint32_t e = r() % 200 - 100, f = r() % 200 - 100;
            off[i] = lit ? hd_pack(e, f) : 0;
        }
        for (int i = 0; i < 16 * HQ_WIDE; i++)
            Q[i] = r() << 2;
        for (int i = 0; i < 16 * 32; i++)
            S[i] = i % 32 < 16 ? hd_saturate(Q[i / 32 * HQ_WIDE + i % 32] +
                                                 (int)(r() % amp) - amp / 2,
                                             0, 65532)
                               : r();
        int g[4];
        for (int i = 0; i < 4; i++)
            g[i] = lit ? 50000 + (int)(r() % 30000) : 65536;
        uint32_t lim = r() & 3 ? 0x30000000 : r() & 0xfffffff,
                 room = (r() % 16384) * 0x10001u;
        t = (struct hq_look){.a = S,
                             .q = Q,
                             .val = val,
                             .pitch = 64,
                             .limit = lim,
                             .offset = off,
                             .room = room,
                             .far = 32 - 14 * 64,
                             .wide = 2 * HQ_WIDE,
                             .past = 32 - 28 * HQ_WIDE,
                             .gain = {{g[0], g[1]}, {g[2], g[3]}}};
        rows = hq_look(&t, half, lit, clip);
        h(&rows, 4);
        h(S, sizeof S);
        h(val, rows * 32);
        h(&t.dev, 4);
        h(&t.bright, 4);
        h(t.bias, 16);
        if (!half && t.dev <= t.limit)
        {
            uint32_t seed = r();
            h(val, sizeof val);
            hq_put_mean(S, val, 32, 131072 / (9 + r() % 91), &seed);
            h(&seed, 4);
            h(S, sizeof S);
        }
        if (k % 4000 > 3991)
            printf("%s %d %d %08x\n", half ? "halve" : "look", lit, clip, H);
    }
    return 0;
}
