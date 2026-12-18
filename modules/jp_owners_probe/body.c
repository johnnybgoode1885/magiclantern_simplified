/* Read-only ownership survey. No locks, MMIO, asynchronous work or engine calls. */
#include <stdint.h>
#ifndef REPLAY
#define READ(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi=1;
static unsigned words[8][3],page;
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
static const unsigned ids[]={0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23};
void rawprobe_run(uint32_t out[4]){
    if(!page)for(unsigned s=0;s<8;s++){
        for(unsigned k=0;k<3;k++)words[s][k]=0;
        unsigned table=ram(0x1ac14c4);
        for(unsigned i=0;i<24;i++){
            unsigned id=ids[i],head=table+8*(id>>16);
            unsigned v=valid(table)&&valid(head)&&ram(0x1ac14bc)==0x1d90684&&
                ram(0x1ac14c0)==0x1d9068c?resource(head,id):3;
            words[s][i/8]|=v<<(4*(i%8));
        }
        if(ram(0x1ac14c4)!=table)words[s][0]=0xffffffff;
        if(s<7)msleep(10);
    }
    out[0]=page+1;
    for(unsigned i=0;i<3;i++)out[i+1]=words[page][i];
    if(++page==8)page=0;
}
