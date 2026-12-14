#include "../../src/rom_guard_5d4.h"
#pragma once
#include "panel_baseline.h"
#ifndef CALL
#define CALL ((int (*)(uint32_t,uint32_t,const uint32_t*,const uint32_t*,const uint32_t*))0xfe2348a1)
#endif
static int owner(void) {
    return ML5D4_CHECK(0xfe2348a0, 0x502f3370u) && RD(0xfe25b0e0)==0xd2121100 &&
        RD(0x3c720)==0x59445247 && RD(0x3c724)==0x02000001 &&
        RD(0x3c728)==0x26a6c && RD(0x3c72c)==2 &&
        RD(0x3c828)==0x26a6c && RD(0x3c82c)==6 &&
        RD(0x3c8ec)==0x26a6c && RD(0x3c8f0)==13 &&
        RD(0x50c4)==38 && RD(0x50c8)==39 &&
        RD(0x3c95c)==0x269fc && RD(0x3c934)==0x5652414d &&
        RD(0x3c944)==928 && RD(0x3c948)==600;
}
static uint32_t read_index(unsigned i) {
    if(!i) return RD(0xd2121014);
    if(i<17) return RD(0xd2121060+4*(i-1));
    unsigned base=0xd2121100;
    i-=17;
    while(i>=17){base+=512;i-=17;}
    return RD(base+4*i);
}
/* Canon's FHD setup passes NULL matrices for a bypassed Grady 1. FE2356C8
 * then writes only its control words (+00, +20), so parameters from an
 * earlier look or 4K setup stay behind. They have no effect on the image. */
enum { PANEL_FIRST=34, PANEL_CONTROL2=PANEL_FIRST+8, PANEL_END=PANEL_FIRST+17 };
static int stock_controls(void){
    uint32_t active[102];
    unsigned n=0;
    for(unsigned i=0;i<102;i++) {
        if(i>PANEL_FIRST && i<PANEL_END && i!=PANEL_CONTROL2) continue;
        active[n++]=read_index(i);
    }
    return ml5d4_fingerprint(active,n*sizeof(*active))==PANEL_STOCK_SUM;
}
static int set_panel(const int16_t *matrix){
    int apply=matrix!=NULL;
    static const int16_t passthrough[9]={4095,0,0,0,4095,0,0,0,4095};
    static const int16_t zero[9]={0};
    static const uint32_t enabled[8]={1,3,0,1,0,0,0,0},off[8]={0};
    const uint32_t a[5]={0,apply?1023:0,(uintptr_t)(apply?matrix:zero),0,apply?3063:4095};
    const uint32_t b[7]={0,apply?1023:0,(uintptr_t)(apply?passthrough:zero),0,1023,0,1023};
    return CALL(0x26a6c,1,apply?enabled:off,a,b);
}

static int panel_matches(const int16_t *m) {
    if(RD(0xd2121300)!=0x311 || RD(0xd2121304)!=0x03ff0000 ||
       RD(0xd212131c)!=0x0bf70000 || RD(0xd2121320)!=0 ||
       RD(0xd2121324)!=0x03ff0000) return 0;
    /* Matrix B and its ranges are part of the submitted state too. */
    for(unsigned i=0;i<5;i++)
        if(RD(0xd2121328+4*i)!=(i%2?0u:4095u)) return 0;
    if(RD(0xd212133c)!=0x03ff0000 || RD(0xd2121340)!=0x03ff0000) return 0;
    for(int i=0;i<9;i+=2) {
        uint32_t pair=m[i]&32767;
        if(i<8) pair|=(uint32_t)(m[i+1]&32767)<<16;
        if(RD(0xd2121308+2*i)!=pair) return 0;
    }
    return 1;
}
