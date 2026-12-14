#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#define REPLAY
static int lv=1,video_mode_resolution,video_mode_fps=25,lv_paused,RECORDING_STATE,gui_state;
static int is_movie_mode(void){return 1;}
static unsigned writes,ticks,stop_at,delay;
static uint32_t regs[2][17];
static void msleep(int t){if(t==20 && ++ticks==stop_at) RECORDING_STATE=1;}
static uint32_t rd(unsigned a) {
    switch(a) {
        case 0xfe25ae80:return 0xd2121020;
        case 0x3ce00:return 0x544d4d47;
        case 0x3ce04:return 0x0a000001;
        case 0x3ce08:return 0x26a6c;
        case 0x3c8e4:return 0x43414d49;
        case 0x3c934:return 0x5652414d;
        case 0x3c944:return 928;
        case 0x3c948:return 600;
        case 0x3c938:return 0x418d0800;
        case 0x6fc0:return 0;
        case 0xfe25b0e0:return 0xd2121100;
        case 0xd2121014:return 0x1000;
    }
    if(a>=0x418d0800&&a<0x418d0800+506*1856) return 0x80908070;
    unsigned off=a-0xd2121100;
    assert(off/1024<2 && off%1024<=64);
    return regs[off/1024][off%1024/4];
}
static void wr(unsigned a,unsigned v){
    unsigned off=a-0xd2121100;
    assert(off/1024<2 && off%1024>=16 && off%1024<=24);
    if(!delay) regs[off/1024][off%1024/4]=v;
    writes++;
}
#define READ_WORD rd
#define WRITE_WORD wr
#include "route.c"
int main(void) {
    unsigned out[4];
    for(int i=0;i<2;i++)for(int j=0;j<17;j++)assert(scanf("%x",&regs[i][j])==1);
    assert(matches(-1));
    video_mode_resolution=3;rawprobe_run(out);assert(!out[0]&&!writes);
    video_mode_resolution=0;step=0;regs[1][1]++;rawprobe_run(out);assert(!out[0]&&!writes);regs[1][1]--;
    step=0;stop_at=30;rawprobe_run(out);assert(out[0]==0xdead001d && matches(-1)&&writes==6);
    step=0;RECORDING_STATE=0;
    rawprobe_run(out);assert(out[0]==0x464d6402 && matches(-1)&&writes==12);
    rawprobe_run(out);assert(out[0]==0x464d6400 && matches(-1)&&writes==18);
    for(int i=2;i<8;i++){rawprobe_run(out);assert(out[0]==0x464e0000+i);}
    rawprobe_run(out);assert(!out[0]&&writes==18);
    step=0;stop_at=ticks+1;rawprobe_run(out);assert(out[0]==0xdead0000 && matches(-1));
    step=0;RECORDING_STATE=0;delay=1;
    rawprobe_run(out);assert(out[0]==0x464d0002);
    for(int j=4;j<=6;j++) regs[1][j]=0;
    assert(!matches(-1)); /* shadow updated only after the final check */
    puts("PASS both banks and restore, 4K refusal, mismatch, recording abort, repeat refusal");
}
