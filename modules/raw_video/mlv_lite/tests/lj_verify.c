#include <assert.h>
#include "../fhd_lj_verify.h"

static uint16_t slot[LJ_CAPTURE_BYTES/2];
static void put_bits(uint8_t *scan, unsigned *bit, unsigned code, unsigned length)
{
    while (length--)
    {
        scan[*bit / 8] |= ((code >> length) & 1u) << (7 - *bit % 8);
        ++*bit;
    }
}

int main(void)
{
    /* SOF14, Canon pair, predictor 1 and a constant 1023 scan. */
    uint8_t p[110]={[86]=0xff,0xda,0,10,2,1,0,2,16,1,0,0};
    uint8_t scan[11] = {0};
    unsigned bit = 0, pos = 98;
    for (unsigned component = 0; component < 2; ++component)
    {
        put_bits(scan, &bit, 0x1fe, 9);
        put_bits(scan, &bit, 1022, 13);
    }
    for (unsigned pixel = 0; pixel < 8; ++pixel) put_bits(scan, &bit, 0x1c, 5);
    put_bits(scan, &bit, 0xe, 4);
    for (unsigned i = 0; i < sizeof(scan); ++i)
    {
        p[pos++] = scan[i];
        if (scan[i] == 0xff) p[pos++] = 0;
    }
    assert(pos == sizeof(p));
    uint16_t first=3000<<2;
    assert(lj_white_mismatch(p,sizeof p,10,&first));
    assert(!lj_white_mismatch(p,sizeof p-1,10,&first));
    assert(!lj_white_mismatch(p,sizeof p,12,&first));
    first=16360<<2;
    assert(!lj_white_mismatch(p,sizeof p,10,&first));
    assert(lj_phase_at(0, 7) == UINT32_MAX);
    assert(lj_phase_at(UINT32_MAX-1, 2) == 4);
    assert(lj_phase_at(10, 38010) == UINT32_MAX);
    assert(lj_phase_at(10, 38009) == 37999);
    assert(lj_input_offset(lj_window_for(3)) == 629440);
    for (unsigned i = 0; i < LJ_WINDOW_COUNT; i++)
    {
        const struct lj_window *w = lj_window_for(i);
        struct lj_samples before = lj_sample(slot, w);
        for (unsigned n = 0; n < 9; n++)
        {
            unsigned rows[] = {0, w->height*9u/10, w->height-1u};
            unsigned cols[] = {0, (w->width/2u)&~7u, w->width-8u};
            unsigned pos = ((w->y + rows[n/3])*LJ_CAPTURE_W + w->x + cols[n%3])*14/16;
            slot[pos] = 0xabc3;
            struct lj_samples after = lj_sample(slot, w);
            assert(lj_changed(&before, &after) && after.word[n] >> 2 == 0x2af0);
            slot[pos] = 0;
            after = lj_sample(slot, w);
            assert(!lj_changed(&before, &after));
        }
    }
    struct lj_history h = {0};
    for (unsigned i = 0; i < LJ_TRACE_N+2; i++)
        lj_remember(&h, &(struct lj_trace){.frame=i});
    assert(h.count == LJ_TRACE_N+2 && h.entries[1].frame == LJ_TRACE_N+1 && h.entries[2].frame == 2);
}
