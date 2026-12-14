#ifndef REPLAY
#error "Retired MMIO probe. Host replay only. See 2026-12-14-filmcolor."
#endif
/* FHD25 Grady chroma pulse. No geometry changes. */
#ifndef REPLAY
#include "dryos.h"
#include "propvalues.h"
#define READ_WORD(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi=1;
static int valid(void) {
    return lv && is_movie_mode() && !RECORDING_STATE && !lv_paused &&
        video_mode_resolution==0 && video_mode_fps==25 &&
        READ_WORD(0xfe25ae80)==0xd2121020 &&
        READ_WORD(0x3ce00)==0x544d4d47 && READ_WORD(0x3ce04)==0x0a000001 &&
        READ_WORD(0x3ce08)==0x26a6c && READ_WORD(0x3c8e4)==0x43414d49 &&
        READ_WORD(0x3c934)==0x5652414d && READ_WORD(0x3c944)==928 &&
        READ_WORD(0x3c948)==600;
}
#ifndef REPLAY
#define WRITE_WORD(a,v) (*(volatile uint32_t *)(uintptr_t)(a)=(v))
#endif
static const uint32_t stock[2][17]={
    {0x311,0x03ff0000,0x7f0e0800,0x7e4c,0x00eb0826,0x009a0000,0x834,0x0bf70000,0,0x03ff0000,0xfff,0,0xfff,0,0xfff,0x03ff0000,0x03ff0000},
    {0x311,0x03ff0000,0x7f1e0777,0x7e69,0x00ce0729,0x00870000,0x735,0x0b770000,0,0x03ff0040,0xfff,0,0xfff,0,0xfff,0x03f80040,0x03c00040}
};
static unsigned base(unsigned i){return 0xd2121100+0x400*i;}
static int matches(int muted) {
    for(int i=0;i<2;i++) for(int j=0;j<17;j++) {
        unsigned expected=(muted==i && j>=4 && j<=6)?0:stock[i][j];
        if(READ_WORD(base(i)+4*j)!=expected) return 0;
    }
    return 1;
}
static int ready(void) {
    return valid() && !gui_state && !READ_WORD(0x6fc0) &&
           READ_WORD(0xfe25b0e0)==0xd2121100 && READ_WORD(0xd2121014)==0x1000;
}
/* Mean absolute U/V deviation from neutral, scaled by 100. No image leaves the body. */
static unsigned color(void) {
    unsigned a=READ_WORD(0x3c938);
    if(a!=0x41678800 && a!=0x417a4800 && a!=0x418d0800) return 0xffffffff;
    unsigned sum=0;
    for(int y=0;y<20;y++) for(int x=0;x<40;x++) {
        unsigned pair=READ_WORD(a+(20+24*y)*1856+(5+11*x)*4);
        int u=(int)(pair&255)-128,v=(int)(pair>>16&255)-128;
        sum+=(u<0?-u:u)+(v<0?-v:v);
    }
    return sum/16;
}
static unsigned step,logdata[6][3];
static void record(unsigned row, unsigned addr) {
    for(unsigned j=0;j<3;j++) logdata[row][j]=READ_WORD(addr+16+j*4);
}
void rawprobe_run(uint32_t out[4]) {
    out[0]=0;out[1]=out[2]=out[3]=0;
    if(step>=8) return;
    if(step>=2) {
        out[0]=0x464e0000|step;
        for(unsigned j=0;j<3;j++) out[1+j]=logdata[step-2][j];
        step++;return;
    }
    if(!ready() || !matches(-1)) {step=8;return;}
    int bank=1-step++;
    unsigned addr=base(bank),r=bank*3;
    out[1]=color();
    if(!ready() || !matches(-1)) {step=8;return;}
    for(unsigned j=4;j<=6;j++) WRITE_WORD(addr+4*j,0);
    record(r,addr);
    unsigned i=0;
    for(;i<100;i++) {
        msleep(20);
        if(!ready() || !matches(bank)) break;
        if(i==50) out[2]=color();
    }
    record(r+1,addr);
    for(unsigned j=4;j<=6;j++)
        if(READ_WORD(addr+4*j)==0) WRITE_WORD(addr+4*j,stock[bank][j]);
    msleep(250);
    record(r+2,addr);
    if(!ready() || !matches(-1)) {step=8;out[0]=0xdead0000|i;return;}
    out[3]=color();
    out[0]=0x464d0000|(i<<8)|(bank*2);
}
