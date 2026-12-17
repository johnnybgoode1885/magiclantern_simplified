#include "../fhd_witness.h"
#include "../fhd_neighbors.h"
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

static int check_rows(void)
{
    static volatile uint16_t src[3*16];
    static struct row_check c;
    static struct row_grid g;
    struct copy_report r = {0};
    for (unsigned i = 0; i < 48; i++) src[i] = i;
    struct copy_sample before = copy_probe(src,16,3);
    CHECK(before.w[0][0]==2 && before.w[1][1]==22 && before.w[2][3]==46);
    copy_compare(&r,1,&before,&before,&before);
    CHECK(r.count == 1 && !r.moved && !r.mismatch);
    src[2]++;
    src[46]++;
    struct copy_sample post = copy_probe(src,16,3);
    src[22]++;
    struct copy_sample dst = copy_probe(src,16,3);
    copy_compare(&r,2,&before,&post,&dst);
    CHECK(r.count==2 && r.moved==1 && r.mismatch==1 && r.last_event==2);
    CHECK(r.moved_mask==5 && r.mismatch_mask==2);
    copy_compare(&r,3,&before,&post,&before);
    CHECK(r.moved==2 && r.mismatch==1 && !r.mismatch_mask);

    c = (struct row_check){0};
    for (unsigned i = 0; i < ROWS_N; i++)
        for (unsigned j = 0; j < ROW_WORDS; j++) g.pixels[i][j] = src[0];
    row_push(&c,&g,0);
    row_push(&c,&g,1);
    CHECK(c.repeats==1 && !c.partial && c.last_mask==255);
    for (unsigned j = 0; j < ROW_WORDS; j++) g.pixels[7][j] = 16383;
    row_push(&c,&g,2);
    CHECK(!c.peak_sum && c.partial==1 && c.last_mask==127);
    for (unsigned j = 0; j < ROW_WORDS; j++) g.pixels[7][j] = 0;
    row_push(&c,&g,3);
    CHECK(c.peak_sum==16383*16 && c.peak_frame==2 && c.peak_row==7);
    c.valid = 0;
    row_push(&c,&g,5);
    CHECK(c.pairs==3 && c.triplets==2);
    row_push(&c,&g,6);
    CHECK(c.pairs==4 && c.triplets==2 && c.repeats==2);
    return 0;
}

#ifndef EMBEDDED_TEST
static uint16_t slot[LJ_CAPTURE_BYTES/2];
int main(void)
{
    int err = check_rows();
    if (err) return err;
    for (unsigned i = 0; i < LJ_CAPTURE_BYTES/2; i++) slot[i] = (uint16_t)(i*17);
    for (unsigned i = 0; i < LJ_WINDOW_COUNT; i++)
    {
        const struct lj_window *w = &lj_windows[i];
        struct row_grid g;
        row_sample(&g,slot,w);
        for (unsigned y = 0; y < 8; y++)
            for (unsigned x = 0; x < 16; x++)
            {
                unsigned line = w->y + (w->height-1)*y/7;
                unsigned col = w->x/8 + (2*x+1)*w->width/256;
                unsigned index = line*1967 + col*7;
                CHECK(g.pixels[y][x] == ((uint16_t)(index*17) >> 2));
            }
    }
    return 0;
}
#endif
