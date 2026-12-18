#include <stdint.h>
#ifndef REPLAY
#define READ(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi=1;
static unsigned words[50][3],page;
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
static const unsigned ids[]={
 0x10010,18,0x3000b,0x20004,0x80001,0x460000,
 0x10011,19,0x3000a,0x20024,0x80000,0x90000,0xb000c,0xb000b,0xb0009,
 0x10014,0x10015,0x10016,0x10017,21,12,0x80002,0x10012,0x10013};
#include "propvalues.h"
#define JP 0x1ac11dc
#define CB 0x1ac40c0
static unsigned recs[2][7]={{0xfedf1a8c,6,42,18,0xfedf1b34,11,35},{0xfedf1ac0,9,43,19,0xfedf1ae4,10,34}};
#include "irq_guard.h"
static int quiet(unsigned obj){
    if(!jpeg_irq_state(0)||!lv||RECORDING_STATE||lv_movie_select!=2||video_mode_resolution!=3||
       video_mode_fps!=25||obj<0x10000||obj>0xfff0000||(obj&3)||
       READ(0x50b0)!=obj||!READ(obj)||!READ(obj+4)||READ(obj+60)||
       READ(0xa054)||READ(0x9fe8)!=0x40d6c000)return 0;
    return !(READ(obj+8)|READ(obj+16)|READ(obj+20)|READ(obj+24)|READ(obj+28)|
        ram(JP)|ram(JP+4)|ram(0xde1410)|ram(0xde1414)|ram(0xde1418));
}
static int available(void){
    unsigned t=ram(0x1ac14c4);
    if(!valid(t)||ram(0x1ac14bc)!=0x1d90684||ram(0x1ac14c0)!=0x1d9068c)return 0;
    for(unsigned i=0;i<15;i++){
        unsigned state=resource(t+8*(ids[i]>>16),ids[i]);
        if(state!=0&&state!=2)return 0;
    }
    return t==ram(0x1ac14c4) && ram(0x1ac14c8)==0x1ac14c8 && ram(0x1ac14cc)==0x1ac14c8;
}
static int active(unsigned obj){
    return ram(0xde1410)==3&&ram(0xde1414)==3&&READ(obj+8)==1 && READ(obj+16)==1 && READ(obj+20)==1 &&
      ram(JP)&&ram(JP+4)&&ram(JP+24)==42&&ram(JP+28)==43&&ram(JP+36)==18&&ram(JP+40)==19&&
      ram(CB)==0x1bbf173&&ram(CB+12)==0x1bbf10b&&ram(CB+16)==0x1bbef7b&&ram(CB+28)==0x1bbef17;
}
#include "third.h"
static void run(void){
    unsigned obj=READ(0x50b0);
    words[0][0]=1;words[0][1]=obj;
    if(!quiet(obj)||!available()||!quiet(obj)||READ(0xfe3b491c)!=0xfedf1b34||
       READ(0xfe5c7db2 & ~3u)>>16!=0xe92d||READ(0xfe5c7e60)!=0x20004945)return;
    unsigned (*prepare)(void*,void*)=(void*)0xfe5c7db3;
    unsigned (*release)(void)=(void*)0xfe5c7e61;
    vectors(40);words[0][0]=2;
    if(prepare(recs[0],recs[1]))return;
    for(unsigned i=0;i<50&&(!active(obj)||!jpeg_irq_state(2));i++)msleep(10);
    words[1][0]=READ(obj+8);words[1][1]=ram(JP);words[1][2]=ram(JP+4);
    for(unsigned i=0;i<2;i++){
        words[2+i][0]=ram(JP+24+4*i);words[2+i][1]=ram(JP+36+4*i);
        words[2+i][2]=ram(0xde1410+4*i);
        words[4+i][0]=ram(CB+16*i);words[4+i][1]=ram(CB+16*i+12);
        words[4+i][2]=READ(obj+16+4*i);
    }
    sample(20);vectors(42);
    unsigned ok=active(obj)&&jpeg_irq_state(2)&&third(obj);
    words[0][0]=3;
    if(release())return;
    for(unsigned i=0;i<50&&(!quiet(obj)||!available());i++)msleep(10);
    words[6][0]=READ(obj+8);words[6][1]=ram(JP);words[6][2]=ram(JP+4);
    vectors(48);words[0][2]=available();
    words[0][0]=!quiet(obj)?4:!ok?5:0;
}
void rawprobe_run(uint32_t out[4]){
    if(page>=50){out[0]=out[1]=out[2]=out[3]=0;return;}
    if(!page)run();
    if(page==13)cleanup();
    out[0]=page+1;
    for(unsigned i=0;i<3;i++)out[i+1]=words[page][i];
    if(page<50)page++;
}
