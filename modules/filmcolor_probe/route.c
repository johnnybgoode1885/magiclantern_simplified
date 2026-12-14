/* Read only, one frozen snapshot of the documented control and coefficient
 * words. No access to unused slots, selector writes or geometry changes. */
#ifndef REPLAY
#include "dryos.h"
#include "propvalues.h"
#define READ_WORD(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi=1;
enum { WORDS=108 };
static uint32_t saved[WORDS];
static unsigned cursor;
static int valid(void) {
    return lv && is_movie_mode() && !RECORDING_STATE && !lv_paused &&
        video_mode_resolution==0 && video_mode_fps==25 &&
        READ_WORD(0xfe25ae80)==0xd2121020 &&
        READ_WORD(0x3ce00)==0x544d4d47 && READ_WORD(0x3ce04)==0x0a000001 &&
        READ_WORD(0x3ce08)==0x26a6c && READ_WORD(0x3c8e4)==0x43414d49 &&
        READ_WORD(0x3c934)==0x5652414d && READ_WORD(0x3c944)==928 &&
        READ_WORD(0x3c948)==600;
}
void rawprobe_run(uint32_t out[4]) {
    out[0]=0;out[1]=out[2]=out[3]=0;
    if(cursor>=WORDS/3) return;
    if(!cursor) {
        if(!valid()) return;
        saved[0]=READ_WORD(0x88e4);
        saved[1]=READ_WORD(0x88e8);
        saved[2]=READ_WORD(0xd2121014);
        for(unsigned i=0;i<16;i++) saved[3+i]=READ_WORD(0xd2121060+4*i);
        for(unsigned n=0;n<5;n++)
            for(unsigned i=0;i<17;i++)
                saved[19+n*17+i]=READ_WORD(0xd2121100+n*0x200+i*4);
        saved[104]=READ_WORD(0x6fc0);
        saved[105]=gui_state;
        saved[106]=READ_WORD(0x3c938);
        saved[107]=READ_WORD(0x3c948);
        if(!valid()) return;
    }
    out[0]=0x46430000|cursor;
    for(unsigned i=0;i<3;i++) out[1+i]=saved[cursor*3+i];
    ++cursor;
}
