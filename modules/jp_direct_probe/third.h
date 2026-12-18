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
#include "job.h"
static volatile unsigned count,rec,stamp;
static unsigned size,output_addr,attached,pinned;
static void *allocation;
#define OP 0xa1ed
#define DCI_ROW 0
#define INPUT (0x46201988u+(28+DCI_ROW)*7434u)
static int parked(void){
    return lv && !RECORDING_STATE && !raw_lv_is_enabled() &&
      (uintptr_t)lv_raw_get_buffer()==0x46201988u && lv_raw_get_width()==4248 &&
      lv_raw_get_bits_per_pixel()==14 && !READ(0xd0026400) &&
      (READ(0xd0026408)|0x40000000)==0x46201988u+7434u*2213;
}
static int stream(void *unused,struct ptp_context *ctx,uint32_t op,
 uint32_t session,uint32_t trans,uint32_t key,uint32_t a,uint32_t b,uint32_t c,uint32_t d){
 if(!ctx||!ctx->send_resp)return 1;
 struct ptp_msg r={.id=PTP_RC_GeneralError,.session=session,.transaction=trans};
 unsigned n=key==0x52340050?7434*720:key==0x52340051?size:0;
 if(session && allocation && n && size && !pinned && ctx->send_data && parked() &&
    !ctx->send_data(ctx->handle,(void*)(key==0x52340050?INPUT:output_addr),n,n,0,0,0)){
    r.param[0]=n;r.param_count=1;r.id=PTP_RC_OK;
 }
 return ctx->send_resp(ctx->handle,&r);
}
static void cleanup(void){
    canon_ptp_handler h=NULL;
    if(attached && !ptp_5d4_find_operation(OP,&h) && h==stream && !ptp_5d4_remove_operation(OP,0))attached=0;
    if(!attached&&!pinned&&allocation){fio_free(allocation);allocation=NULL;}
    words[13][0]=attached;words[13][1]=pinned;words[13][2]=!!allocation;
}
/* Shadow only. Each five-page sample groups selectors, geometry, DMA and unpackers. */
static void sample(unsigned page_index){
    const unsigned offsets[]={
        0x13050,0x13080,0x13250,
        0x13068,0x13268,0x13098,
        0x1309c,0x130d0,0x130cc,
        0x5020,0x5024,0x5470,
        0x8064,0x8074,0x371fc
    };
    for(unsigned i=0;i<15;i++)
        words[page_index+i/3][i%3]=ram(0xd6c000+offsets[i]);
}
static void vectors(unsigned base){
    for(unsigned i=0;i<3;i++){
        words[base][i]=READ(0x20420+128*i);
        words[base+1][i]=ram(0x1aca274+128*i);
    }
}
static void done(uint32_t a,uint32_t b){
    (void)a;
    stamp=get_us_clock();
    rec=b;
    for(unsigned i=0;i<3;i++){
        words[16][i]=ram(CB+i*16);
        words[17][i]=ram(CB+i*16+12);
        words[18][i]=ram(0x1ac40a8+i*4);
        words[19][i]=ram(0xde1410+i*4);
    }
    sample(30);vectors(46);
    count++;
}
static int third(unsigned obj){
    words[8][0]=ram(0xd92410);words[8][1]=ram(0xd92408);words[8][2]=1;
    if(ram(0x1ac2dd0)||!jpeg_irq_state(2)||!parked()||!active(obj)||ram(0xde1418)||READ(0xa054)||ram(0xd92410)!=0x08a41d0a||
       ram(0xd92408)!=0x06201988||RECORDING_STATE)return 0;
    unsigned table=ram(0x1ac14c4);
    words[8][2]=2;
    if(valid(table))words[9][0]=resource(table+8,0x10012),words[9][1]=resource(table,6),words[9][2]=resource(table,12);
    if(!valid(table)||resource(table+8,0x10012)||resource(table,6)||resource(table,12))return 0;
    words[8][2]=3;
    void *mem=fio_malloc(OUTMAX+0x80000);
    if(!mem)return 0;
    unsigned B=((unsigned)mem+4095)&~4095u;
    words[8][2]=4;words[8][1]=B;
    if(B<0x40010000||B>0x7ef80000){fio_free(mem);return 0;}
    unsigned input=INPUT,output=B+0x60000;
    volatile uint32_t *job=configure(B,input,output);
    void (*set)(volatile uint32_t *,void (*)(uint32_t,uint32_t))=(void*)0xfe55e61f;
    void (*stop)(void)=(void*)0xfe55e65b;
    unsigned t0=get_us_clock(),prev=ram(0xdc4c08);
    while(ram(0xdc4c08)==prev && (unsigned)get_us_clock()-t0<55000){}
    unsigned edge=get_us_clock(),current=ram(0xdc4c08);
    if(current==prev||!active(obj)||!parked()){fio_free(mem);return 0;}
    allocation=mem;output_addr=output;pinned=1;
    *U(output)=0;
    *U(0x40da31fc)=0; /* fresh unpack-ready shadow */
    set(job,done);
    while((unsigned)get_us_clock()-edge<7500 &&
      ((unsigned)get_us_clock()-edge<4000||!jpeg_irq_state(3)||ram(0xda31fc)!=32||ram(0xde1418)!=3||
      ram(0xd92908)!=(input&0x3fffffff)+112||ram(0xd710f0)!=0x203||
      ram(0xd92208)!=(output&0x3fffffff))) {}
    for(unsigned i=0;i<3;i++)words[7][i]=ram(0xde1410+4*i);
    words[8][0]=ram(CB+32);words[8][1]=ram(CB+44);words[8][2]=ram(0x1ac2dd0+20);
    words[9][0]=ram(0xd6c000+0x26908);words[9][1]=ram(0xd6c000+0x26910);words[9][2]=ram(0xd6c000+0x50f0);
    words[11][0]=ram(0xd6c000+0x26208);words[11][1]=ram(0xd6c000+0x5208);words[11][2]=output&0x3fffffff;
    int ok=words[11][0]==words[11][2]&&words[11][1]==82&&active(obj)&&words[7][0]==3&&words[7][1]==3&&words[7][2]==3&&
      words[8][2]==44&&words[9][0]==(input&0x3fffffff)+112&&words[9][1]==0x02cf1c00&&words[9][2]==0x203;
    sample(25);vectors(44);
    unsigned started=0,valid_result=0;
    words[14][0]=ok|(parked()<<1)|((current==ram(0xdc4c08))<<2)|((READ(0xa054)==(unsigned)done)<<3)|((ram(0xd92208)==(output&0x3fffffff))<<4);words[14][1]=ram(0x1ac2dd0);words[14][2]=get_us_clock()-edge;
    words[15][2]=ram(0xda31fc);
    if(ok && jpeg_irq_state(3) && words[15][2]==32 && parked() && current==ram(0xdc4c08) && (unsigned)get_us_clock()-edge<8500 && READ(0xa054)==(unsigned)done && !count &&
       ram(0x1ac2dd0) && ram(0xd92208)==(output&0x3fffffff)){
        words[15][0]=started=1;
        unsigned t=get_us_clock();
        ((void(*)(void))0xfe55e641)();
        for(unsigned i=0;i<35&&!count;i++)msleep(10);
        unsigned addr=rec&0x3fffffff;
        if(count==1 && !(rec&0x80000003u) && addr>=4096 && addr<=0x3ffffff4){
            words[15][1]=valid_result=1;
            words[12][0]=ram(addr);words[12][1]=ram(addr+4);words[12][2]=stamp-t;
        }
    }
    if(!started)msleep(30);
    stop();
    for(unsigned i=0;i<50&&(READ(0xa054)||ram(0xde1418)||ram(0x1ac2dd0));i++)msleep(10);
    sample(35);
    words[10][0]=READ(0xa054);words[10][1]=ram(0xde1418);words[10][2]=count;
    if(READ(0xa054)||ram(0xde1418)||ram(0x1ac2dd0)||(started?!valid_result:!!count))return 0;
    pinned=0;
    if(!valid_result||words[12][1]||words[12][0]<4096||words[12][0]>OUTMAX||
       (READ(output)&65535)!=0xd8ff)return 0;
    size=words[12][0];
    canon_ptp_handler h=NULL;
    if(ptp_5d4_find_operation(OP,&h)!=25||ptp_5d4_add_operation(OP,stream,0))return 0;
    attached=1;
    return 1;
}
