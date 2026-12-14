/* 5D4 1.3.3 stock 4K25. Observe RAM only, no hooks or engine access. */
#include "dryos.h"
#include "propvalues.h"
#ifndef READ_WORD
#define READ_WORD(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
#define W(a) READ_WORD(a)
const uint32_t rawprobe_abi=1;
enum { ROWS=28, SAMPLES=5 };
static uint32_t saved[SAMPLES+1][ROWS][3];
static unsigned count, draining, cursor;

static int mode_ok(unsigned state)
{
    return lv && is_movie_mode() && (unsigned)RECORDING_STATE==state &&
           video_mode_resolution==3 && video_mode_fps==25;
}
static int ram(unsigned p)
{
    unsigned phys=p&0x3fffffff;
    return !(p&0x80000003) && phys>=0x10000 && phys<=0x03ffff00;
}
/* Each pass revalidates the entire chain. Read only the first block. */
static void observe(uint32_t r[][3], unsigned base)
{
    r[0][0]=W(0x7bc8);
    r[0][1]=W(0xb7b0);
    r[0][2]=W(0x50bc);
    r[1][0]=W(0x41ac33fc);
    r[1][1]=W(0x41ac3400);
    r[1][2]=W(0x41ad6628);
    for(unsigned i=0;i<2;i++){
        r[2+i][0]=W(0x41ac3404+i*8);
        r[2+i][1]=W(0x41ac3408+i*8);
        r[2+i][2]=W(0x41ad6648+i*4);
        unsigned reader=base+0x58a00+i*256;
        r[4+i][0]=W(reader+8);
        r[4+i][1]=W(reader+16);
        r[4+i][2]=W(reader+24);
    }
    unsigned s=r[0][0];
    if(!ram(s))return;
    unsigned c=r[6][0]=W(s+20);
    r[6][1]=W(s+24);
    r[6][2]=W(0xb7b4);
    if(!ram(c) || c!=r[6][2] || W(c)!=0xfef271ca)return;
    r[7][0]=W(s+32);
    r[7][1]=W(s+40);
    r[7][2]=W(s+44);
    for(unsigned i=0;i<2;i++){
        unsigned req=r[8+i][0]=W(c+40+4*i);
        if(!ram(req))continue;
        unsigned job=r[8+i][1]=W(req);
        if(!ram(job))continue;
        r[8+i][2]=W(job+44);
        r[10+i][0]=W(job+4);
        r[10+i][1]=W(job+24);
        r[10+i][2]=W(job+40);
    }
}
static int snapshot(unsigned state)
{
    if(!mode_ok(state) || W(0xfe0f5158)!=0x7bc8 || W(0xfe125530)!=0xb7b0 ||
       W(0xfedd9f48)!=0xfef271ca || W(0xfe159ee0)!=0x20008)return 0;
    unsigned root=W(0x9fe8),phys=root&0x3fffffff;
    if(!ram(root) || phys>0x03f00000 || W(0x41ac14b8)!=phys)return 0;
    uint32_t (*r)[3]=saved[count];
    r[0][0]=state;
    r[0][1]=get_ms_clock();
    r[0][2]=root;
    observe(r+1,root|0x40000000);
    r[13][0]=W(0x41ad6b14);
    r[13][1]=W((root|0x40000000)+0x5944);
    r[13][2]=W((root|0x40000000)+0x5450);
    observe(r+14,root|0x40000000);
    r[26][0]=W(0x9fe8);
    r[26][1]=W(0x41ac14b8);
    r[26][2]=mode_ok(state);
    r[27][0]=RECORDING_STATE;
    r[27][1]=get_ms_clock();
    r[27][2]=W(0x7bc8);
    return 1;
}
void rawprobe_run(uint32_t out[4])
{
    memset(out, 0, 4 * sizeof(*out));
    if (!draining) {
        unsigned state = RECORDING_STATE;
        if (!count || (state == 2 && count < SAMPLES)) {
            if (!snapshot(count ? 2 : 0))
                return;
            ++count;
        } else if (count > 1 && !state) {
            /* One separate post-stop slot. Keep active samples even if
             * Live View has already changed and this last check fails. */
            snapshot(0);
            draining = 1;
        }
        out[0] = 0x534fffff;
        out[1] = count;
        out[2] = state;
        out[3] = draining;
        return;
    }
    if (cursor >= (count+1) * ROWS)
        return;
    out[0] = 0x534f0000 | cursor;
    memcpy(out+1, saved[cursor / ROWS][cursor % ROWS], 12);
    ++cursor;
}
