/* 5D4 1.3.3. Observe stock HD100 Orca DS RAM, no engine access. */
#include "dryos.h"
#include "propvalues.h"
#ifndef READ_WORD
#define READ_WORD(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi=1;
enum { ROWS=26, SAMPLES=5 };
static uint32_t saved[SAMPLES+1][ROWS][3];
static unsigned count, draining, cursor;

static int mode_ok(unsigned state)
{
    return lv && is_movie_mode() && (unsigned)RECORDING_STATE==state &&
           video_mode_resolution==1 && video_mode_fps==100;
}

static void markers(uint32_t r[][3],unsigned base)
{
    r[0][0]=READ_WORD(0xf204);
    r[0][1]=READ_WORD(0xf208);
    r[0][2]=READ_WORD(0xf210);
    for(unsigned i=0;i<3;i++)
        r[1][i]=READ_WORD(base+0x5964+i*4);
    r[2][0]=READ_WORD(base+0x5450);
    r[2][1]=READ_WORD(base+0x5460);
    r[2][2]=READ_WORD(base+0x551c);
    r[3][0]=READ_WORD(0x50bc);
    r[3][1]=READ_WORD(0x50c4);
    r[3][2]=READ_WORD(0x50c8);
}
static int snapshot(unsigned state)
{
    if (!mode_ok(state) || READ_WORD(0xfe2b2f64)!=0xf210 ||
        READ_WORD(0xfe1129f0)!=0x7bdc || READ_WORD(0xfe0f7578)!=0x217f4ab4 ||
        READ_WORD(0xfe0f757c)!=0xf1bb202c)
        return 0;
    unsigned root=READ_WORD(0x9fe8), phys=root&0x3fffffff;
    if ((root&0x80000003) || phys<0x4000 || phys>0x03f00000 ||
        READ_WORD(0x41ac14b8)!=phys) return 0;
    unsigned base=root|0x40000000;
    uint32_t (*r)[3]=saved[count];
    r[0][0]=state;
    r[0][1]=get_ms_clock();
    r[0][2]=root;
    markers(r+1,base);
    r[5][0]=READ_WORD(0xf20c);
    r[5][1]=READ_WORD(0xf200);
    r[5][2]=READ_WORD(0x26af4);
    static const unsigned ch[3]={41,44,48};
    static const unsigned offset[3]={0x58c00,0x26900,0x58a00};
    for(unsigned i=0;i<3;i++) {
        unsigned start=base+offset[i], n=ch[i];
        r[6+i][0]=READ_WORD(0x9e7c+4*n);
        r[6+i][1]=READ_WORD(0x41ac1368+4*n);
        r[6+i][2]=READ_WORD(start);
        r[9+i][0]=READ_WORD(start+8);
        r[9+i][1]=READ_WORD(start+16);
        r[9+i][2]=READ_WORD(start+24);
        r[12+i][0]=READ_WORD(0x41acff7c+8*n);
        r[12+i][1]=READ_WORD(0x41acff80+8*n);
        r[12+i][2]=READ_WORD(0x3f064+8*n);
        r[15][i]=READ_WORD(0x4c250+i*4);
    }
    for(unsigned i=0;i<2;i++) {
        r[16+i][0]=READ_WORD(0x3c678+40*i);
        r[16+i][1]=READ_WORD(0x3ccf8+112*i);
        r[16+i][2]=READ_WORD(0x3c728+16*i);
    }
    r[18][0]=READ_WORD(0x3c71c);
    r[18][1]=READ_WORD(0x3c72c);
    r[18][2]=READ_WORD(0x3c73c);
    for(unsigned i=0;i<3;i++)
        r[19][i]=READ_WORD(base+offset[i]+8);
    markers(r+20,base);
    r[24][0]=READ_WORD(0x9fe8);
    r[24][1]=READ_WORD(0x41ac14b8);
    r[24][2]=READ_WORD(0xf20c);
    r[25][0]=mode_ok(state);
    r[25][1]=get_ms_clock();
    r[25][2]=RECORDING_STATE;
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
        out[0] = 0x484fffff;
        out[1] = count;
        out[2] = state;
        out[3] = draining;
        return;
    }
    if (cursor >= (count+1) * ROWS)
        return;
    out[0] = 0x484f0000 | cursor;
    memcpy(out+1, saved[cursor / ROWS][cursor % ROWS], 12);
    ++cursor;
}
