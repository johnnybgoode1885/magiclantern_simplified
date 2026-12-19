#include "../../src/rom_guard_5d4.h"
#include <stdint.h>
#ifndef REPLAY
#define READ(a) (*(const volatile uint32_t *)(uintptr_t)(a))
#endif

static unsigned words[107][3];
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
/* Only these two resources are outside the shared JPEG list. */
static unsigned jp_id(unsigned i){
    if(i==20)return 12;
    if(i==22)return 0x10012;
    return READ(0xfeb603c0+4*i);
}
#include "propvalues.h"
#define JP 0x1ac11dc
#define CB 0x1ac40c0
#include "irq_guard.h"
static unsigned held;
static int quiet(unsigned obj){
    if(!jpeg_irq_state(0)||!lv||RECORDING_STATE||lv_movie_select!=2||video_mode_resolution!=3||
       video_mode_fps!=25||obj<0x10000||obj>0xfff0000||(obj&3)||
       READ(0x50b0)!=obj||!READ(obj)||!READ(obj+4)||READ(obj+60)||
       READ(0xa054)||READ(0x9fe8)!=0x40d6c000)return 0;
    return !(READ(obj+8)|READ(obj+16)|READ(obj+20)|READ(obj+24)|READ(obj+28)|
        ram(JP)|ram(JP+4)|(ram(0xde1410)^held)|ram(0xde1414)|ram(0xde1418));
}
static int available(void){
    if(!ML5D4_CHECK(0xfeb603c0, 0xac3761acu) || !ML5D4_CHECK(0xfeb603dc, 0x03229f55u))return 0;
    unsigned t=ram(0x1ac14c4);
    if(!valid(t)||ram(0x1ac14bc)!=0x1d90684||ram(0x1ac14c0)!=0x1d9068c)return 0;
    for(unsigned i=0;i<23;i++){
        if(i>=15&&i!=20&&i!=22)continue;
        unsigned state=resource(t+8*(jp_id(i)>>16),jp_id(i));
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
#include "end.h"
#include "unpack.h"
static unsigned launched;
static int ours(void);
static unsigned locked(void);
#include "trial.h"

static void done(unsigned a,unsigned b){(void)a;stamp=get_us_clock();words[47][0]=READ(0x20420);words[47][1]=ram(0x1aca274);words[47][2]=ram(0x1aca374);rec=b;count++;}
static unsigned locked(void){
    unsigned mask=0,t=ram(0x1ac14c4);
    if(!valid(t))return 0;
    for(unsigned i=0;i<9;i++){
        unsigned id=jp_id(6+i);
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
/* Poll only for the first few milliseconds. Fall back to the original
 * sleeping wait on slow paths so other tasks can service the request. */
#define BRIEF_WAIT(limit,pending) do { \
    unsigned mark=get_us_clock(); \
    while((pending) && (unsigned)get_us_clock()-mark<11000u){} \
    for(unsigned j_=0;j_<(limit)&&(pending);j_++)msleep(10); \
} while(0)
/* The second descriptor owns disjoint buffers. Canon configures
 * writer 6 after the lock acquisition and callback installation.
 * Check both DMA destinations against this job, never a stale alias. */
static int new_pair(unsigned B){
    return previous[1]&&previous[1]!=output_addr&&output_addr==B+0x60000&&
        READ(0xa054)==(unsigned)done&&parked()&&!count&&defaults0()&&
        !ram(JP)&&!ram(JP+4)&&!READ(0x204a0)&&!READ(0x20520)&&
        !ram(0x1aca274)&&!ram(0x1aca2f4)&&
        READ(0xd0026208)==(output_addr&0x3fffffff)&&
        READ(0xd0030108)==((B&0x3fffffff)+0x1000)&&
        READ(0xd0026908)==LOWER_DMA&&!READ(0xd0026900)&&
        !READ(0xd0026200)&&!READ(0xd0030100)&&
        READ(0xd0120000)==0x1010000;
}
static int coherent(unsigned B){
    if(!new_pair(B)||!ours()||locked()!=0x1ff||ram(0xd92208)!=(output_addr&0x3fffffff)||
       ram(0xd7e000)!=0x80000000||ram(0xda31f0)!=0x80000000||
       ram(0xda3b18)!=0x80000000||ram(0xda31fc)!=32||
       ram(0xd71208)!=82||ram(0xd710f0)!=0x203||ram(0x1ac2de4)!=44)return 0;
    for(unsigned i=0;i<10;i++)if(ram(0xd6f238+i*4)!=READ(0xfedf1ae8+i*8))return 0;
    return 1;
}
/* Between consecutive stock jobs, FE55E65A waits for the Stop
 * reply and clears the local callback. The engine RAM snapshot can
 * still describe the completed job. Never reuse its descriptor. */
static int stopped(unsigned obj){
    return parked() && defaults0() && !READ(0xa054) && held==3 &&
        READ(0x50b0)==obj && !READ(obj+60) && !READ(obj+8) &&
        !READ(obj+16)&&!READ(obj+20)&&!READ(obj+24)&&!READ(obj+28)&&
        lv_movie_select==2&&video_mode_resolution==3&&video_mode_fps==25&&
        !ram(JP)&&!ram(JP+4)&&!ram(0xde1414)&&ram(0xde1410)==3&&
        !READ(0x204a0)&&!READ(0x20520)&&
        !READ(0xd0026200)&&!READ(0xd0026900)&&!READ(0xd0030100)&&
        !READ(R0_DMA)&&!READ(W0_DMA)&&!(READ(CORE0)&1);
}
#ifdef JP_RECORDER
#include "settle.h"
#endif
static void run(void){
    unsigned obj=READ(0x50b0);
    words[0][0]=1;
    words[68][0]=quiet(obj);words[68][1]=available();words[68][2]=parked();
    if(!power_ready()||!quiet(obj)||!available()||!parked()||ram(0x1ac2dd0)||!READ(0x9f4c)||!READ(0x9f50)||
       !ML5D4_CHECK(0xfe2f599e, 0x45b9fb31u)||!ML5D4_CHECK(0xfe2f5a20, 0x8fb386ddu)||
       READ(0x105fc)!=0xd0100000||READ(0x10608)!=1||READ(0x10614)!=2||
       READ(0x105b4)!=0xfe1588e9||!ML5D4_CHECK(0xfeb53fc0, 0xe1d05525u))return;
    for(unsigned i=0;i<9;i++)if(READ(0xfedf1ac0+i*4)!=jp_id(6+i))return;
    for(unsigned i=0;i<10;i++)if(READ(0xfedf1ae4+i*8)!=0xd0003238+i*4||ram(0xd6f238+i*4))return;
    void *mem=fio_malloc(OUTMAX+0x80000);
    if(!mem){words[0][1]=1;return;}
    unsigned B=((unsigned)mem+4095)&~4095u;
    if(B<0x40010000||B>0x7df80000||!quiet(obj)||!available()||!parked()){fio_free(mem);return;}
    void *out0=fio_malloc(OUTMAX+0x2000);
    unsigned D=((unsigned)out0+4095)&~4095u;
    if(!out0||D<0x40010000||D>0x7d5f0000||!quiet(obj)||!available()||!parked()){
        words[0][1]=2;if(out0)fio_free(out0);
        fio_free(mem);return;
    }
    extra0=fio_malloc(OUTMAX+0x2000);extra2=fio_malloc(OUTMAX+0x80000);
    unsigned next0=((unsigned)extra0+4095)&~4095u,next2=((unsigned)extra2+4095)&~4095u;
    if(!extra0||!extra2||next0<0x40010000||next2<0x40010000||next0>0x7e5f0000||next2>0x7e5f0000){
        words[0][1]=extra0?4:3;fio_free(out0);fio_free(mem);return;
    }
    unsigned base_time=get_us_clock(),wall=get_ms_clock();
    int ok=0;
    for(unsigned job_index=0;job_index<PAIR_COUNT;job_index++){
    SELECT_INPUT(job_index);
#ifdef JP_QUEUE
    if(!jp_wait_slot(job_index)){ok=0;break;}
#endif
    unsigned iter=job_index!=0;
    unsigned tick=get_us_clock();
#ifdef JP_ROLL
    unsigned *log=jr.log[job_index%22];
    memset(log,0,sizeof(jr.log[0]));
    log[0]=tick;
#endif
    if(iter){
        if(!stopped(obj)||!ok){ok=0;break;}
        unsigned tmp=D;D=next0;next0=tmp;
        tmp=B;B=next2;next2=tmp;
        memset(&words[80],0,9*sizeof(words[0]));
        memset(words,0,60*sizeof(words[0]));
        count=rec=stamp=launched=stamp0=0;
        events0[0]=events0[1]=values0[0]=values0[1]=0;
    }
    ok=0;
    volatile uint32_t *job=configure(B,INPUT,B+0x60000);
    void (*set)(volatile uint32_t *,void (*)(unsigned,unsigned))=(void*)0xfe55e61f;
    words[0][0]=2;
    output_addr=B+0x60000;allocation=mem;pinned=1;
    *U(output_addr)=0;*U(D)=0xabcdef23;*U(D+OUTMAX-4)=0xdeadbeef;
    *U(0x40da31fc)=0;
    /* Direct 1440-row diagnostic. Reader 43 native RAW14 format. */
    feed=UPPER_DATA;words[0][2]=feed;
    words[11][1]=ram(0xda3218);words[11][2]=ram(0xda3224);
    if(iter?!stopped(obj):(!parked()||!quiet(obj)||!available()))break;
    unsigned *timing=words[72+4*iter];
    timing[0]=get_us_clock()-tick;
    set(job,done);
    timing[1]=get_us_clock()-tick;
    if(iter){
        unsigned mark=get_us_clock();
        unsigned seen=ram(0xdc4c08),sample=mark;
        do {
            unsigned dt=get_us_clock()-mark;
            unsigned ptr=ram(0xdc4c08),at=get_us_clock();
            if(ptr!=seen){words[87][0]=ptr;words[87][1]=sample;words[87][2]=at;}
            sample=at;seen=ptr;
#ifdef JP_ROLL
            jp_pump();
            words[88][1]=at;
            if(READ(0xd0026208)==(output_addr&0x3fffffff)){
                if(!log[1])log[1]=at-tick;
                /* Poll the cheap ready flags before walking the whole
                 * ownership table. Always require the full check to exit. */
                if(ram(0xda31fc)!=32){log[2]=1;continue;}
                if(ram(0xda31f0)!=0x80000000){log[2]=2;continue;}
                if(ram(0xd92208)!=(output_addr&0x3fffffff)){log[2]=3;continue;}
                if(coherent(B))break;
                log[2]=!new_pair(B)?4:
                    !ours()?5:locked()!=0x1ff?6:7;
            }
#elif defined(JP_OVERLAP)
            jp_watch(1);
            if(jp_frames[1].copied && !jp_frames[1].hash)
                jp_frames[1].hash=jp_stride_hash(jp_input[1]);
            if(READ(0xd0026208)==(output_addr&0x3fffffff) && coherent(B))break;
#endif
            if(!words[80][0]&&READ(0xd0026208)==(output_addr&0x3fffffff))words[80][0]=dt+1;
#ifndef JP_ROLL
            if(ptr!=words[88][0] && words[87][0] && words[80][0])break;
#endif
            words[88][0]=ptr;
        }while((unsigned)get_us_clock()-mark<36000);
        words[82][0]=get_us_clock()-mark;
        words[88][0]=seen;words[88][1]=sample;
    }
    int fresh=iter&&coherent(B);
#ifdef JP_ROLL
    log[3]=get_us_clock()-tick;
#endif
    if(iter){
        words[81][0]=fresh;words[81][1]=words[87][2]-words[87][1];words[81][2]=get_us_clock()-tick;
    }
#ifdef JP_ROLL
    /* The normal fallback sleeps through a writer terminal. Keep polling
     * acquisition during late Set and require complete coherence before
     * programming either route. No extra Set or Start on expiry. */
    if(iter && !fresh){
        unsigned late=get_us_clock();
        do {
            jp_pump();
            if(jr.fault)break;
            fresh=coherent(B);
        }while(!fresh && (unsigned)get_us_clock()-late<24000u);
        log[3]=get_us_clock()-tick;
    }
    if(!iter)
#endif
    if(!fresh)BRIEF_WAIT(30,!ours()||locked()!=0x1ff);
    unsigned map_time=get_us_clock();
    timing[2]=map_time-tick;
#ifdef JP_ROLL
    if(!iter)
#endif
    for(unsigned tries=0;!fresh&&tries<25;tries++){
        unsigned mapped=0;
        for(unsigned i=0;i<10;i++)mapped+=ram(0xd6f238+i*4)==READ(0xfedf1ae8+i*8);
        if(mapped==10)break;
        if((unsigned)get_us_clock()-map_time>=11000u)msleep(10);else tries=0;
    }
#ifdef JP_ROLL
    jp_pump();
#endif
    snapshot(1);
    words[2][0]=locked();words[2][1]=ram(0x1ac2dd0);words[2][2]=ram(0x1aca374);
    words[60+iter*3][0]=get_us_clock()-tick;
#ifdef JP_ROLL
    if(!jr.fault && (!iter || fresh))
#endif
    if((iter?new_pair(B):(ours()&&words[2][0]==0x1ff))&&ram(0xde1410)==held){
        if(!held){power0(1);held=3;}
        BRIEF_WAIT(25,ram(0xde1410)!=3);
        snapshot(3);words[60+iter*3][1]=get_us_clock()-tick;
        words[4][0]=ram(0x1aca274);words[4][1]=READ(0x20420);words[4][2]=locked();
        if((iter?new_pair(B):(ours()&&words[4][2]==0x1ff))&&ram(0xde1410)==3){
#ifdef JP_ROLL
            jp_pump();
#endif
            words[5][0]=READ(0xd0026800);words[5][1]=READ(0xd0058400);words[5][2]=READ(0xd0100000);
            if(!words[5][0]&&!words[5][1]&&!(words[5][2]&1)&&!READ(0xd0100044)){
                words[6][0]=set_raw0();words[6][1]=READ(0xd0100080);words[6][2]=READ(0xd0100084);
                words[7][0]=READ(0xd0120080);words[7][1]=READ(0xd0120084);words[7][2]=READ(0xd0100000);
                ok=!words[6][0]&&words[6][1]==0x5a00800&&words[6][2]==0x20e;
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
            words[22][0]=READ(MIRROR(R0_DMA+0xd0));words[22][1]=READ(MIRROR(R0_DMA+0xd8));words[22][2]=READ(MIRROR(R0_DMA+0xd4));
            words[28][0]=READ(IN0);words[28][1]=READ(OUT0);words[28][2]=valid_maps;
            for(unsigned i=0;i<ACTIVE_REGS;i++)if(READ(MIRROR(route_regs[i]))&&!(i==16&&READ(MIRROR(IN0))==0x202)&&!(i==17&&READ(MIRROR(OUT0))==5)){valid_maps=0;words[58][0]|=1u<<i;}
            words[59][1]=READ(MIRROR(IN0));words[59][2]=ram(0xd71470);if(words[59][2]&&words[59][2]!=0x202)valid_maps=0;
            words[58][1]=ram(0xd7f0c0);words[58][2]=ram(0xd7f048);words[59][0]=READ(MIRROR(OUT0));
            if(!words[22][2]&&!ram(0xd7f0c0)&&!ram(0xd7f048)&&valid_maps&&words[7][0]==0x2d00800&&words[7][1]==0x20e&&(iter?new_pair(B):(ours()&&locked()==0x1ff))&&ram(0xde1410)==3&&
               !READ(R0_DMA)&&!READ(W0_DMA)&&!(READ(CORE0)&1)&&
               !(READ(IN0)&0x7fffffff)&&!(READ(OUT0)&0x7fffffff)){
                if(words[59][2]==0x202)dma_write(0xd0005470,0);
                dma_write(R0_DMA+0xd4,0x80000000);
#ifdef JP_ROLL
                jp_pump();
#endif
                words[29][0]=route((feed&0x3fffffff),D&0x3fffffff);
                words[23][0]=READ(MIRROR(R0_DMA+0xd0));words[23][1]=READ(MIRROR(R0_DMA+0xd8));words[23][2]=READ(R0_DMA+4);
                for(unsigned i=0;i<18;i++)words[30+i/3][i%3]=READ(MIRROR(route_regs[i]));
                for(unsigned j=0;j<3;j++)words[55][j]=READ(MIRROR(route_regs[j+18]));
                words[56][0]=ram(0xd7f268);words[56][1]=ram(0xd7f098);words[56][2]=ram(0xd7f0c0);
                words[37][0]=READ(R0_DMA+8);words[37][1]=READ(W0_DMA+8);words[37][2]=READ(0xd0026908);
                words[38][0]=ram(0xd92910);words[38][1]=ram(0xd7f098);words[38][2]=ram(0xd92914);
                words[39][0]=READ(0xd0026900);words[39][1]=READ(0xd0026200);words[39][2]=READ(0xd0120000);
                if(words[37][0]!=(feed&0x3fffffff)||words[37][1]!=(D&0x3fffffff)||words[37][2]!=LOWER_DMA||words[38][0]!=0x2cf1c00||words[38][1]!=2)words[29][0]|=1u<<24;
                words[36][0]=READ(R0_DMA);words[36][1]=READ(W0_DMA);words[36][2]=READ(CORE0);
                int result=0;
                if(!words[29][0]&&(iter?new_pair(B):(ours()&&locked()==0x1ff))&&ram(0xde1410)==3&&defaults0())
                {
                    words[60+iter*3][2]=get_us_clock()-tick;
#ifdef JP_ROLL
                    jp_pump();
#endif
                    result=trial(D,B);
#ifdef JP_ROLL
                    if(launched)log[8]=first_start;
#endif
                    words[74+4*iter][0]=ram(0x1ac2dfc);words[74+4*iter][1]=ram(0x1ac4584);words[74+4*iter][2]=ram(0x1ac2e08);
                    words[75+4*iter][0]=ram(0x1ac2e00);words[75+4*iter][1]=ram(0x1ac2e04);words[75+4*iter][2]=ram(0x1ac2dd0);
                    words[61+iter*3][0]=get_us_clock()-tick;
                    if(launched){words[70][iter]=words[35][1]-tick;
                    words[71][iter]=words[35][1]+words[34][2]-base_time;}
                }
                words[46][0]=result;
                if(result<0){words[11][0]=1;if(installed0()&&!READ(CORE0+0x44))remove0();return;}
                dma_write(R0_DMA+0xd4,0x80000000);
                restore_route();
                *U(MIRROR(R0_DMA+0xd4))=words[22][2];
                if(words[59][2]==0x202)dma_write(0xd0005470,0x202);
                for(unsigned i=0;i<ACTIVE_REGS;i++)if(READ(MIRROR(route_regs[i]))!=saved[i])words[29][1]|=1u<<i;
                words[29][2]=D;
                ok=result==1&&!(words[29][0]|words[29][1]|words[36][0]|words[36][1]|(words[36][2]&1));
            }
        }
        /* Core 0 DMA and IRQs are detached before dropping core 2. */
        snapshot(8);words[61+iter*3][1]=get_us_clock()-tick;
    }
#ifdef JP_ROLL
    jp_pump();
#endif
    unsigned stop_time=get_us_clock();
    words[73+4*iter][0]=stop_time-tick;
    ((void(*)(void))0xfe55e65b)();
    words[73+4*iter][1]=get_us_clock()-tick;
#ifdef JP_ROLL
    jp_pump();
    if(jr.fault)ok=0;
#endif
    if(!iter){
        words[83][0]=ram(0x1ac2dd0);words[83][1]=ram(0x1aca374);words[83][2]=ram(0xde1418);
        words[84][0]=ram(0xd6f238);words[84][1]=locked();words[84][2]=READ(0xa054);
        words[85][0]=READ(0xd0026200);words[85][1]=READ(0xd0026900);words[85][2]=READ(0xd0030100);
    }
    int between=job_index+1<PAIR_COUNT&&ok&&count==1&&launched==1&&stopped(obj);
    if(!between){
    BRIEF_WAIT(75,!quiet(obj)||ram(0x1ac2dd0)||locked()||!available());
    words[73+4*iter][2]=get_us_clock()-tick;
    snapshot(9);
#ifdef JP_RECORDER
    words[27][0]=jp_settle_routes(words[54]);
#else
    for(unsigned i=0;i<10;i++)if(ram(0xd6f238+i*4))words[27][0]|=1u<<i;
#endif
    words[10][0]=locked();words[10][1]=ram(0x1ac2dd0);words[10][2]=count;
    if(!quiet(obj)||!defaults0()||ram(0x1ac2dd0)||count!=launched||words[10][0]||words[27][0]){
        if(held&&defaults0()&&!ram(0x1ac2dd0)&&ram(0xde1410)==3){
            power0(0);held=0;BRIEF_WAIT(25,ram(0xde1410));
        }
        words[11][0]=1;return;
    }
    }else words[73][2]=get_us_clock()-tick;
    if(ok)ok=launched&&words[32][0]>=4096&&words[32][0]<=OUTMAX&&!words[32][1]&&words[32][2]==0xc4ffd8ff;
    words[61+iter*3][2]=get_us_clock()-tick;
    words[62+iter*3][0]=words[48][0];
    words[62+iter*3][1]=words[31][2];
    words[62+iter*3][2]=ok?values0[1]+words[32][0]:0;
    if(!ok||(!between&&!available())||!values0[1]||values0[1]>OUTMAX||READ(D)!=0xc4ffd8ff){ok=0;break;}
    unsigned log_index=job_index%6;
    words[89+log_index*2][0]=words[71][iter];
    words[89+log_index*2][1]=words[48][0];
    words[89+log_index*2][2]=words[31][2];
    words[90+log_index*2][0]=values0[1];
    words[90+log_index*2][1]=words[32][0];
    words[90+log_index*2][2]=words[86][1];
    words[101+log_index][0]=words[81][2];words[101+log_index][1]=words[81][1];words[101+log_index][2]=words[88][2]-words[87][2];
    if(job_index+1<PAIR_COUNT){
        previous[0]=D;previous[1]=output_addr;
        previous[2]=values0[1];previous[3]=words[32][0];
        words[66][0]=previous[2];words[66][1]=previous[3];words[66][2]=ram(0xde1410);
    }
#ifdef JP_QUEUE
    jp_publish(job_index,D,output_addr,values0[1]);
#endif
    words[69][0]=job_index+1;
    }
    if(held){
        if(words[69][0]<PAIR_COUNT)BRIEF_WAIT(75,!quiet(obj)||ram(0x1ac2dd0)||locked()||!available());
        power0(0);held=0;
        BRIEF_WAIT(25,ram(0xde1410));
    }
    snapshot(67);
    if(!quiet(obj)||!defaults0()||!available()||ram(0x1ac2dd0)){words[11][0]=1;return;}
    if(words[69][0]!=PAIR_COUNT)ok=0;
    words[69][1]=get_us_clock()-base_time;words[69][2]=get_ms_clock()-wall;
    if(ok){
        ok=values0[1]>=4096&&values0[1]<=OUTMAX&&READ(D)==0xc4ffd8ff&&publish_pair();
        words[12][0]=values0[1];
    }
    if(ok){size=values0[1];second=mem;bottom_addr=output_addr;bottom_size=words[32][0];output_addr=D;allocation=out0;}
#ifdef JP_QUEUE
    else {allocation=out0;second=mem;}
#else
    else fio_free(out0);
#endif
    pinned=0;words[0][0]=ok?0:3;
}
