/* Read-only ownership survey. No locks, MMIO, asynchronous work or engine calls. */
#include <stdint.h>
#ifndef REPLAY
#define READ(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif
const uint32_t rawprobe_abi=1;
static unsigned words[12][3],page;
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
static void sample(unsigned *out){
    unsigned busy=0,missing=0,invalid=0,table=ram(0x1ac14c4);
    if(!valid(table)||ram(0x1ac14bc)!=0x01d90684||ram(0x1ac14c0)!=0x01d9068c){
        out[0]=0;out[1]=0;out[2]=0xffffffff;return;
    }
    for(unsigned i=0;i<24;i++){
        unsigned id=READ(0xfedf640c+4*i);
        unsigned state=(id>>16)>51?3:resource(table+8*(id>>16),id);
        if(state==1)busy|=1u<<i;
        if(state==2)missing|=1u<<i;
        if(state==3)invalid|=1u<<i;
    }
    if(ram(0x1ac14c8)!=0x1ac14c8||ram(0x1ac14cc)!=0x1ac14c8)invalid|=1u<<24;
    if(ram(0x1ac2a18)||ram(0x1ac5f90))invalid|=1u<<25;
    if(ram(0x1ac14c4)!=table)invalid|=1u<<26;
    out[0]=busy;out[1]=missing;out[2]=invalid;
}
void rawprobe_run(uint32_t out[4]){
    if(!page){
        if(READ(0xfe9fd804)!=0x01ac14c8 || READ(0xfedf640c)!=0x1000f ||
           READ(0xfedf6468)!=0x100001 || READ(0xfea5c46c)!=0x01ac5f90){
            out[0]=0;out[1]=out[2]=out[3]=0xffffffff;return;
        }
        sample(words[0]);
        words[1][0]=ram(0x1ac2a18);words[1][1]=ram(0x1ac5f90);words[1][2]=ram(0x1ac14c4);
        words[2][0]=ram(0x1ac14c8);words[2][1]=ram(0x1ac14cc);words[2][2]=ram(0x1ac5fc4);
        sample(words[3]);
        unsigned table=words[1][2];
        for(unsigned i=0;i<8;i++){
            unsigned head=table+(i<4?6:11)*8;
            unsigned *row=words[4+i];
            row[0]=row[1]=row[2]=0;
            if(!valid(table))continue;
            unsigned first=ram(head+4),last=ram(head);
            switch(i%4){
            case 0:row[0]=head;row[1]=first;row[2]=last;break;
            case 1:row[0]=READ(head+4);row[1]=READ(head);row[2]=READ(0x1ac14c4);break;
            case 2:if(valid(first)&&first!=head){row[0]=ram(first-4);row[1]=ram(first);row[2]=ram(first+8);}break;
            case 3:if(valid(last)&&last!=head){row[0]=ram(last-4);row[1]=ram(last+4);row[2]=ram(last+8);}break;
            }
        }
    }
    out[0]=0x504f5300|page;
    for(unsigned i=0;i<3;i++)out[1+i]=words[page][i];
    if(++page==12)page=0;
}
