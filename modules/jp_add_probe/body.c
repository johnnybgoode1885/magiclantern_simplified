#include <stdint.h>
#ifndef REPLAY
#define READ(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi=1;
static unsigned words[60][3],page;
static int valid(unsigned p){
    return !(p&3) && p>=0x01000000 && p<=0x03fff000;
}
static unsigned ram(unsigned a){return READ(0x40000000u|a);}
static unsigned resource(unsigned head,unsigned id){
    unsigned prev=head,cur=ram(head+4),state=2;
    for(unsigned count=0;count<256;count++){
        if(cur==head)return ram(head)==prev?state:3;
        if(!valid(cur)||ram(cur)!=prev||ram(cur-4)!=0x01d90684)return 3;
        unsigned key=ram(cur+8);
        if((key>>16)!=(id>>16))return 3;
        if(key==id){
            unsigned held=ram(cur+12);
            if(state!=2||held>1)return 3;
            state=held;
        }
        prev=cur;cur=ram(cur+4);
    }
    return 3;
}
#ifndef REPLAY
#include "dryos.h"
#endif
#include "propvalues.h"
#define JP 0x1ac11dc
#define CB 0x1ac40c0
#include "irq_guard.h"
static int quiet(unsigned obj){
    if(!jpeg_irq_state(0)||!lv||RECORDING_STATE||lv_movie_select!=2||video_mode_resolution!=3||
       video_mode_fps!=25||obj<0x10000||obj>0xfff0000||(obj&3)||
       READ(0x50b0)!=obj||!READ(obj)||!READ(obj+4)||READ(obj+60)||
       READ(0xa054)||READ(0x9fe8)!=0x40d6c000)return 0;
    return !(READ(obj+8)|READ(obj+16)|READ(obj+20)|READ(obj+24)|READ(obj+28)|
        ram(JP)|ram(JP+4)|ram(0xde1410)|ram(0xde1414)|ram(0xde1418));
}
#include "../rawusb/rawprobe.h"
#include "module.h"
#include "ptp.h"
#include "timer.h"
#include "raw.h"
#include "../ptp_5d4.h"
extern int raw_lv_is_enabled(void);
#include "mem.h"
#include "fio-ml.h"
#define U(a) ((volatile uint32_t *)(uintptr_t)(a))
#define OUTMAX (16u<<20)
static unsigned states(void){
    unsigned t=ram(0x1ac14c4),mask=0;
    if(!valid(t)||ram(0x1ac14bc)!=0x1d90684||ram(0x1ac14c0)!=0x1d9068c)return ~0u;
    for(unsigned i=0;i<7;i++){
        unsigned id=READ(0xfeb5a774+4*i);
        if((id>>16)>5)return ~0u;
        unsigned state=resource(t+8*(id>>16),id);
        mask|=state<<(2*i);
    }
    return mask;
}
/* Diagnostic only. No path launch, MMIO access, or resource request. */
extern void PauseLiveView(void);
extern int ResumeLiveView(void);
static void sample(unsigned p){
    words[p][0]=states();words[p][1]=lv;words[p][2]=lv_paused;
    words[p+1][0]=ram(0x1ac3970);words[p+1][1]=ram(0x1ac3978);words[p+1][2]=ram(0x1ac3974);
    words[p+2][0]=READ(0xa0fc);words[p+2][1]=READ(0xa114);words[p+2][2]=READ(0xa128);
    words[p+3][0]=ram(0xd9c800);words[p+3][1]=ram(0xd9ca00);words[p+3][2]=ram(0xd92200);
}
static void run(void){
    sample(0);
    if(!quiet(READ(0x50b0))||lv_paused||ml_shutdown_requested||sensor_cleaning||raw_lv_is_enabled())return;
    PauseLiveView();msleep(500);
    sample(4);
    if(lv_paused){words[12][0]=ResumeLiveView();msleep(1500);}
    sample(8);
    words[14][0]=lv_paused||!lv;
}
void rawprobe_run(uint32_t out[4]){
    if(!page)run();
    if(page>=15){out[0]=out[1]=out[2]=out[3]=0;return;}
    out[0]=page+1;
    for(unsigned i=0;i<3;i++)out[i+1]=words[page][i];
    page++;
}
