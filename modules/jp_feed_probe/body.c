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
static const unsigned ids[]={
 0x10010,18,0x3000b,0x20004,0x80001,0x460000,
 0x10011,19,0x3000a,0x20024,0x80000,0x90000,0xb000c,0xb000b,0xb0009,
 0x10014,0x10015,0x10016,0x10017,21,12,0x80002,0x10012,0x10013};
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
static int available(void){
    unsigned t=ram(0x1ac14c4);
    if(!valid(t)||ram(0x1ac14bc)!=0x1d90684||ram(0x1ac14c0)!=0x1d9068c)return 0;
    for(unsigned i=0;i<23;i++){
        if(i>=15&&i!=20&&i!=22)continue;
        unsigned state=resource(t+8*(ids[i]>>16),ids[i]);
        if(state!=0&&state!=2)return 0;
    }
    return t==ram(0x1ac14c4) && ram(0x1ac14c8)==0x1ac14c8 && ram(0x1ac14cc)==0x1ac14c8;
}
#include "prepare.h"
#include "power.h"
#include "third.h"
#define SPLIT
#define LOCAL_FORMATTER
#include "route.h"
#include "irq0.h"

static void done(unsigned a,unsigned b){(void)a;stamp=get_us_clock();words[47][0]=READ(0x20420);words[47][1]=ram(0x1aca274);words[47][2]=ram(0x1aca374);rec=b;count++;}
static unsigned locked(void){
    unsigned mask=0,t=ram(0x1ac14c4);
    if(!valid(t))return 0;
    for(unsigned i=0;i<9;i++){
        unsigned id=ids[6+i];
        if(resource(t+8*(id>>16),id)==1)mask|=1u<<i;
    }
    return mask;
}
static void snapshot(unsigned p){
    for(unsigned i=0;i<3;i++)words[p][i]=ram(0xde1410+i*4);
}
static int ours(void){
    return !READ(0x20420)&&!ram(0x1aca274)&&!ram(0x1aca2f4)&&ram(0x1aca374)==0x1c34571&&
        !ram(JP)&&!ram(JP+4)&&ram(0x1ac2dd0)&&READ(0xa054)==(unsigned)done&&
        ram(0xde1418)==3&&!ram(0xde1414)&&parked()&&!count;
}
static void run(void){
    unsigned obj=READ(0x50b0);
    words[0][0]=1;
    if(!quiet(obj)||!available()||!parked()||ram(0x1ac2dd0)||!READ(0x9f4c)||!READ(0x9f50)||
       READ(0xfe2f599c)>>16!=0xe92d||READ(0xfe2f5a20)!=0x41f0e92d||
       READ(0x105fc)!=0xd0100000||READ(0x10608)!=1||READ(0x10614)!=2||
       READ(0x105b4)!=0xfe1588e9||READ(0xfeb53fc0)!=0x02040100)return;
    for(unsigned i=0;i<9;i++)if(READ(0xfedf1ac0+i*4)!=ids[6+i])return;
    for(unsigned i=0;i<10;i++)if(READ(0xfedf1ae4+i*8)!=0xd0003238+i*4||ram(0xd6f238+i*4))return;
    void *mem=fio_malloc(OUTMAX+0x80000);
    if(!mem)return;
    unsigned B=((unsigned)mem+4095)&~4095u;
    if(B<0x40010000||B>0x7ef80000||!quiet(obj)||!available()||!parked()){fio_free(mem);return;}
    void *out0=fio_malloc(OUTMAX+0x2000);
    unsigned D=((unsigned)out0+4095)&~4095u;
    if(!out0||D<0x40010000||D>0x7ef80000||!quiet(obj)||!available()||!parked()){
        if(out0)fio_free(out0);
        fio_free(mem);return;
    }
    volatile uint32_t *job=configure(B,INPUT,B+0x60000);
    void (*set)(volatile uint32_t *,void (*)(unsigned,unsigned))=(void*)0xfe55e61f;
    words[0][0]=2;
    output_addr=B+0x60000;allocation=mem;pinned=1;
    *U(output_addr)=0;*U(D)=0xabcdef23;*U(D+OUTMAX-4)=0xdeadbeef;
    *U(0x40da31fc)=0;
    set(job,done);
    for(unsigned i=0;i<30&&(!ours()||locked()!=0x1ff);i++)msleep(10);
    snapshot(1);
    words[2][0]=locked();words[2][1]=ram(0x1ac2dd0);words[2][2]=ram(0x1aca374);
    int ok=0;
    if(ours()&&!ram(0xde1410)&&words[2][0]==0x1ff){
        power0(1);
        for(unsigned i=0;i<25&&ram(0xde1410)!=3;i++)msleep(10);
        snapshot(3);
        words[4][0]=ram(0x1aca274);words[4][1]=READ(0x20420);words[4][2]=locked();
        if(ours()&&ram(0xde1410)==3&&words[4][2]==0x1ff){
            words[5][0]=READ(0xd0026800);words[5][1]=READ(0xd0058400);words[5][2]=READ(0xd0100000);
            if(!words[5][0]&&!words[5][1]&&!(words[5][2]&1)&&!READ(0xd0100044)){
                words[6][0]=set_raw0();words[6][1]=READ(0xd0100080);words[6][2]=READ(0xd0100084);
                words[7][0]=READ(0xd0120080);words[7][1]=READ(0xd0120084);words[7][2]=READ(0xd0100000);
                ok=!words[6][0]&&words[6][1]==0x4400800&&words[6][2]==0x20e;
                for(unsigned i=0;i<10;i++){
                    unsigned a=READ(0xfedf1ae4+8*i);
                    words[12+i][0]=ram(0xd6c000+(a&0xfffff));
                    words[12+i][1]=READ(0xd0026800+i*4);
                    words[12+i][2]=READ(0xd0058400+i*4);
                }
            }
        }
        if(ok){
            for(unsigned i=0;i<15;i++)words[22+i/3][i%3]=READ((0xd0013000+(unsigned[]){0x40,0x48,0x50,0x54,0x5c,0x60,0x64,0x68,0x98,0x9c,0xa0,0xc0,0xc8,0xcc,0xd0}[i]));
        }
        if(ok){
            ok=0;
            unsigned valid_maps=1;
            for(unsigned i=0;i<10;i++)
                if(words[12+i][0]!=READ(0xfedf1ae8+i*8))valid_maps=0;
            words[28][0]=READ(IN0);words[28][1]=READ(OUT0);words[28][2]=valid_maps;
            for(unsigned i=0;i<ACTIVE_REGS;i++)if(READ(MIRROR(route_regs[i]))&&!(i==17&&READ(MIRROR(OUT0))==5)){valid_maps=0;words[58][0]|=1u<<i;}
            words[58][1]=ram(0xd7f0c0);words[58][2]=ram(0xd7f048);words[59][0]=READ(MIRROR(OUT0));
            if(!ram(0xd7f0c0)&&!ram(0xd7f048)&&valid_maps&&words[7][0]==0x4300800&&words[7][1]==0x20e&&ours()&&locked()==0x1ff&&ram(0xde1410)==3&&
               !READ(R0_DMA)&&!READ(W0_DMA)&&!(READ(CORE0)&1)&&
               !(READ(IN0)&0x7fffffff)&&!(READ(OUT0)&0x7fffffff)){
                words[29][0]=route(((INPUT-1088*7434)&0x3fffffff)+112,D&0x3fffffff);
                for(unsigned i=0;i<18;i++)words[30+i/3][i%3]=READ(MIRROR(route_regs[i]));
                for(unsigned j=0;j<3;j++)words[55][j]=READ(MIRROR(route_regs[j+18]));
                words[56][0]=ram(0xd7f268);words[56][1]=ram(0xd7f098);words[56][2]=ram(0xd7f0c0);
                words[37][0]=READ(R0_DMA+8);words[37][1]=READ(W0_DMA+8);words[37][2]=READ(0xd0026908);
                words[38][0]=ram(0xd92910);words[38][1]=ram(0xd7f098);words[38][2]=ram(0xd92914);
                words[39][0]=READ(0xd0026900);words[39][1]=READ(0xd0026200);words[39][2]=READ(0xd0120000);
                if(words[37][0]!=0x6234710||words[37][1]!=(D&0x3fffffff)||words[37][2]!=0x69eb190||words[38][0]!=0x42f1c00||words[38][1]!=2)words[29][0]|=1u<<24;
                words[36][0]=READ(R0_DMA);words[36][1]=READ(W0_DMA);words[36][2]=READ(CORE0);
                unsigned edge=get_us_clock(),prev=ram(0xdc4c08);
                while(ram(0xdc4c08)==prev&&(unsigned)get_us_clock()-edge<55000){}
                words[42][0]=ram(0xda31fc);words[42][1]=ram(0xd92208);words[42][2]=ram(0xd710f0);
                if(!words[29][0]&&!words[36][0]&&!words[36][1]&&!(words[36][2]&1)&&
                   !words[39][0]&&!words[39][1]&&!(words[39][2]&1)&&
                   words[42][0]==32&&words[42][1]==(output_addr&0x3fffffff)&&words[42][2]==0x203&&
                   ram(0xd71208)==82&&ram(0x1ac2de4)==44&&ours()&&locked()==0x1ff&&
                   ram(0xde1410)==3&&ram(0xdc4c08)!=prev){
                    words[44][0]=defaults0();words[44][1]=READ(0xd0100044);words[44][2]=READ(0x4580);
                    if(defaults0()&&!words[44][1]&&!words[44][2]&&READ(0xfe1589f0)==0xfe157729&&READ(0xfe1589fc)==0x10578){
                    words[45][0]=install0();words[45][1]=READ(0x20420);words[45][2]=ram(0x1aca374);
                    if(!words[45][0]&&installed0()&&!events0[0]&&!events0[1]&&parked()&&!ram(0x1aca274)&&ram(0x1aca374)==0x1c34571&&locked()==0x1ff){
                    prev=ram(0xdc4c08);edge=get_us_clock();
                    while(ram(0xdc4c08)==prev&&(unsigned)get_us_clock()-edge<55000){}
                    if(ram(0xdc4c08)!=prev&&parked()&&installed0()&&ram(0x1aca374)==0x1c34571&&!count&&READ(0xa054)==(unsigned)done&&ram(0xde1418)==3&&ram(0xde1410)==3){
                    unsigned t=get_us_clock();
                    words[43][0]=1;
                    ((void(*)(void))0xfe55e641)();
                    for(unsigned i=0;i<35&&!count;i++)msleep(10);
                    if(ram(0xde1418)==3){
                        for(unsigned j=0;j<2;j++){unsigned a=j?0xd0026200:0xd0026900;words[49+j][0]=READ(a);words[49+j][1]=READ(a+8);words[49+j][2]=READ(a+0x30);}
                        words[51][0]=READ(0xd0120000);words[51][1]=READ(0xd0120044);words[51][2]=READ(0xd0120020);
                    }
                    words[52][0]=READ(output_addr);words[52][1]=ram(0x1aca374);words[52][2]=READ(0xa054);
                    snapshot(53);words[54][0]=count;words[54][1]=locked();words[54][2]=ram(0x1ac2dd0);
                    unsigned addr=rec&0x3fffffff;
                    if(count==1&&!(rec&0x80000003u)&&addr>=4096&&addr<=0x3ffffff4){
                        words[40][0]=ram(addr);words[40][1]=ram(addr+4);words[40][2]=stamp-t;
                        if(!words[40][1]&&words[40][0]>=4096&&words[40][0]<=OUTMAX&&
                           (READ(output_addr)&65535)==0xd8ff)size=words[40][0];
                    }
                    words[43][1]=READ(R0_DMA)|READ(W0_DMA)|(READ(CORE0)&1);
                    words[43][2]=(READ(D)!=0xabcdef23)||(READ(D+OUTMAX-4)!=0xdeadbeef);
                    }
                    }
                    if(READ(0x20420)==0xfe157729)words[46][0]=remove0();
                    words[46][1]=READ(0x20420);words[46][2]=defaults0();
                    words[48][0]=events0[0];words[48][1]=events0[1];words[48][2]=ram(0x1aca374);
                    }
                }
                words[57][0]=ram(0xd7f068);words[57][1]=ram(0xd7f268);words[57][2]=ram(0xd7f098);
                restore_route();
                for(unsigned i=0;i<ACTIVE_REGS;i++)if(READ(MIRROR(route_regs[i]))!=saved[i])words[29][1]|=1u<<i;
                words[29][2]=D;
                ok=!(words[29][0]|words[29][1]|words[36][0]|words[36][1]|(words[36][2]&1));
            }
        }
        power0(0);
        for(unsigned i=0;i<25&&ram(0xde1410);i++)msleep(10);
        snapshot(8);
    }
    ((void(*)(void))0xfe55e65b)();
    for(unsigned i=0;i<75&&(!quiet(obj)||ram(0x1ac2dd0)||locked()||!available());i++)msleep(10);
    snapshot(9);
    for(unsigned i=0;i<10;i++)if(ram(0xd6f238+i*4))words[27][0]|=1u<<i;
    words[10][0]=locked();words[10][1]=ram(0x1ac2dd0);words[10][2]=count;
    if(!quiet(obj)||!defaults0()||ram(0x1ac2dd0)||count!=words[43][0]||words[10][0]||words[27][0]||words[43][1]||words[43][2]){words[11][0]=1;return;}
    fio_free(out0);pinned=0;words[0][0]=3;
    canon_ptp_handler h=NULL;
    if(!ok||!size||!parked()||ptp_5d4_find_operation(OP,&h)!=25||ptp_5d4_add_operation(OP,stream,0))return;
    attached=1;words[0][0]=0;
}
void rawprobe_run(uint32_t out[4]){
    if(page>=60){out[0]=out[1]=out[2]=out[3]=0;return;}
    if(!page)run();
    if(page==41)cleanup();
    out[0]=page+1;
    for(unsigned i=0;i<3;i++)out[i+1]=words[page][i];
    page++;
}
