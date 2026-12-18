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
    static const unsigned extra[]={0x30001,0x50002,0x10009,0x1000b,7,0x20010,0x30025,0x5001c,0x5001d};
    for(unsigned i=0;i<24;i++){
        unsigned id=i<15?READ(0xfeb7d7d0+i*4):extra[i-15];
        unsigned g=id>>16;
        if(g>5 && g!=32)return;
        words[i][0]=id;
        words[i][1]=resource(t+8*g,id);
    }
    for(unsigned j=0;j<3;j++){
        unsigned ch=(unsigned[]){35,37,7}[j];
        words[24+j][0]=ch;
        words[24+j][1]=ram(0x1acff7c+8*ch);
        words[24+j][2]=ram(0x1acff80+8*ch);
    }
    words[27][0]=ram(0xd710b4);words[27][1]=ram(0xd71024);words[27][2]=ram(0xd7120c);
    words[28][0]=ram(0x1ac1028);words[28][1]=ram(0x1ac102c);words[28][2]=1;
    for(unsigned i=0;i<8;i++)words[i][2]=READ((0xa130+(unsigned[]){8,12,36,60,64,68,0,4}[i]));
    for(unsigned i=0;i<12;i++)words[i+8][2]=ram(0x1ac3b44+i*4);
    words[20][2]=ram(0xd6c000+0x5510);
    words[21][2]=ram(0xd6c000+0x5514);
    words[22][2]=ram(0xd6c000+0x520c);
    words[23][2]=1;
}
void rawprobe_run(uint32_t out[4]){
    if(!page)run();
    if(page>=29){out[0]=out[1]=out[2]=out[3]=0;return;}
    out[0]=page+1;
    for(unsigned i=0;i<3;i++)out[i+1]=words[page][i];
    page++;
}
