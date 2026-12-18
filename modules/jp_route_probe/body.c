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
#ifndef REPLAY
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
#include "module.h"
#include "ptp.h"
#endif
static void run(void){
    unsigned t=ram(0x1ac14c4);
    if(!valid(t)||ram(0x1ac14bc)!=0x1d90684||ram(0x1ac14c0)!=0x1d9068c)return;
    for(unsigned i=0;i<288;i++){
        unsigned group=i<96?5:i<160?1:i<224?3:0;
        unsigned index=i<96?i:(i-96)%64;
        unsigned state=resource(t+8*group,(group<<16)|index);
        words[i/48][i/16%3]|=state<<(2*(i%16));
    }
    if(ram(0x1ac14b8)!=0xd6c000)return;
    static const unsigned offsets[]={
        0x37010,0x37014,0x37070,0x37078,0x370d8,0x37240,
        0x8060,0x8064,0x8070,0x8074,0x8090,0x8094,
        0x8120,0x8124,0x8260,0x827c,0x8bc0,0x8c58,
        0x5020,0x5024,0x5510,0x5514,0x5518,0x551c,
        0x5000,0x5004,0x5008,0x500c,0x5010,0x5014,
        0x5018,0x501c,0x5200,0x5204,0x5208,0x520c,
        0x5210,0x5214,0x5218,0x521c,0x5220,0x5224,
        0x5228,0x522c,0x5230,0x5234,0x5238,0x523c
    };
    for(unsigned i=0;i<sizeof(offsets)/sizeof(*offsets);i++)
        words[6+i/3][i%3]=ram(0xd6c000+offsets[i]);
    words[22][0]=READ(0x1363c);
    words[22][1]=READ(0x13640);
    words[22][2]=READ(0x135f4);
    words[23][0]=1;
}
void rawprobe_run(uint32_t out[4]){
    if(!page)run();
    if(page>=24){out[0]=out[1]=out[2]=out[3]=0;return;}
    out[0]=page+1;
    for(unsigned i=0;i<3;i++)out[i+1]=words[page][i];
    page++;
}
