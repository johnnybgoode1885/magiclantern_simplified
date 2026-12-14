/* 5D4.133 temporary SS disk test. No filesystem or direct MMIO access. */
#ifndef HOST_TEST
#include "dryos.h"
#include "mem.h"
#include "arm-mcr.h"
#endif
#include <stdint.h>
#include <string.h>
#include "../usbstor/msc/native.h"
#define bot_init diag_bot_init
#define bot_class diag_bot_class
#define bot_in diag_bot_in
#define bot_out diag_bot_out
#define bot_reset diag_bot_reset
#include "../usbstor/msc/bot.c"
#include "media.h"
const uint32_t rawprobe_abi=1;
static unsigned pos;
static uint32_t report[32];
static uint8_t sector[512];
#define COUNT_BLOCKS (sizeof(blocks)/sizeof(blocks[0]))
static int read_sector(void *ctx,uint32_t lba,uint8_t *dst,uint32_t count)
{
    if(lba>=2880 || !count || count>2880-lba) return 0;
    memset(dst,0,512*count);
    for(unsigned i=0;i<COUNT_BLOCKS;i++)
        if(blocks[i].lba>=lba && blocks[i].lba-lba<count)
            memcpy(dst+(blocks[i].lba-lba)*512,blocks[i].data,512);
    return 1;
}
static __attribute__((noinline)) int disk_check(void)
{
    struct bot b;
    struct bot_medium m={0,2880,read_sector,0,0};
    uint8_t setup[8]={161,254,0,0,0,0,1,0}, reply=255, csw[13];
    uint8_t cmd[31]={'U','S','B','C',1,0,0,0,0,2,0,0,128,0,10,0x28};
    cmd[23]=1;
    if(!bot_init(&b,&m)||bot_class(&b,setup,&reply)!=1||reply) return 0;
    for(unsigned i=0;i<COUNT_BLOCKS;i++)
    {
        cmd[19]=blocks[i].lba>>8;
        cmd[20]=blocks[i].lba;
        if(bot_out(&b,cmd,31)!=31 || bot_in(&b,sector,512)!=512 ||
           memcmp(sector,blocks[i].data,512) || bot_in(&b,csw,13)!=13 ||
           le32(csw)!=0x53425355 || le32(csw+4)!=1 || le32(csw+8) || csw[12]) return 0;
    }
    cmd[12]=0;
    cmd[15]=0x2a;
    if(bot_out(&b,cmd,31)!=31 || bot_out(&b,sector,512)!=512 ||
       bot_in(&b,csw,13)!=13 || csw[12]!=1 || b.key!=7) return 0;
    return COUNT_BLOCKS;
}
#ifndef HOST_TEST
static int ram(uint32_t p)
{
    return !(p&3) && (p&~0x40000000u)>=0x10000 && (p&~0x40000000u)<0x1ffff000;
}
static uint32_t word(uint32_t p) {return *(volatile uint32_t *)p;}
#include "receive.h"
#include "class.h"
static uint8_t desc[64] __attribute__((aligned(64)));
static __attribute__((noinline)) int disk_send(uint8_t *dma)
{
    struct bot b;
    struct bot_medium m={0,2880,read_sector,0,0};

    typedef int (*pipe_fn)(uint32_t,void*,unsigned,unsigned,unsigned*);
    pipe_fn send=(pipe_fn)0xfe33e5e1;
    unsigned done=0;
    if(!bot_init(&b,&m)) return 0;

    for(unsigned j=0;j<2;j++)
    {
        unsigned start=get_ms_clock();
        while(!class_pending && (unsigned)get_ms_clock()-start<600) msleep(10);
        if(!class_pending || !serve_class(&b,dma)) return 11;
    }
    for(unsigned i=0;i<48;i++)
    {
        if(!wait_command(dma)) return 5;
        uint32_t size=le32(dma+8);
        if(size>32768 || !(dma[12]&128) || bot_out(&b,dma,31)!=31) return 6;
        int got=bot_in(&b,dma,size);
        if(got<=0 || (unsigned)got!=size || bot_in(&b,dma+32768,13)!=13) return 9;
        if(send(0x3c63c,dma,size,0,&done) || done!=size) return 1;
        if(send(0x3c63c,dma+32768,13,0,&done) || done!=13) return 2;
    }
    /* Deliberately let the final receive time out before handing back. */
    return wait_command(dma) ? 10 : 3;
}
static void snapshot(void)
{

    report[0]=0x50495045;
    report[1]=disk_check();
    report[2]=word(0xf970);
    report[3]=word(0xf974);
    if(ram(report[2]) || report[2]==0xfef43b80)
        report[4]=msc_config((const uint8_t*)report[2],report[3],desc,sizeof(desc));
    report[5]=word(0x9890);
    report[6]=word(0xf940);
    uint32_t t=report[7]=word(0x416e4);
    if(!ram(t) || word(t)!=0xfe4cfa61 || word(t+4)!=0xfe4cfa95) return;
    uint32_t cp=report[8]=word(t+64), bulk=report[9]=word(t+68);
    if(cp!=0x98b8||!ram(bulk)) return;
    uint32_t out=report[10]=word(bulk),in=report[11]=word(bulk+4);
    if(out!=0x3c644||in!=0x3c63c) return;
    for(unsigned i=0;i<1;i++)
    {
        uint32_t c=word(cp+4*i),o=word(out+4*i),a=word(in+4*i);
        uint32_t *p=report+12+i*10;
        p[0]=c;p[1]=o;p[2]=a;
        if(!ram(c)||!ram(o)||!ram(a)) continue;
        p[3]=word(c+24); p[4]=word(c+28); p[5]=word(c+32);
        p[6]=word(o+28); p[7]=word(o+32); p[8]=word(o+44); p[9]=word(a+44);
        p[10]=word(a+8); p[11]=word(a+36); p[12]=word(a+68); p[13]=word(a+72);
        p[14]=word(o+8); p[15]=word(o+36); p[16]=word(o+68); p[17]=word(o+72);
        p[18]=word(bulk+3272); p[19]=word(o+76);
        if(report[1]!=5 || report[4]!=44 || report[5]!=2 || p[3]!=0xfe4cf2e1 ||
           p[4]!=t || p[6]!=0xfe31c961 || p[7]!=bulk || p[8]!=0xfe31c935 ||
           p[9]!=0xfe31c90b || p[10]!=1 || p[11]!=0xfe31d015 || p[12] ||
           p[13]!=1024 || p[14] || p[15]!=0xfe31d02b || p[16] || p[17]!=1024 ||
           p[18]!=1 || p[19]!=1) return;
        uint8_t *dma=fio_malloc(32768+1024);
        if(!dma) return;
        /* Acknowledge the transport first, before touching any owner. */
        unsigned sent=0;
        int (*send)(uint32_t,void*,unsigned,unsigned,unsigned*)=(void*)0xfe33e5e1;
        memcpy(dma,"MLREADY1",8);
        if(send(0x3c63c,dma,8,0,&sent) || sent!=8) { fio_free(dma); return; }
        uint32_t flags=cli();
        volatile uint32_t *slot=(volatile uint32_t *)(o+28);
        int ok=word(0x9890)==2 && word(0x3c63c)==a && word(0x3c644)==o &&
            !word(a+68) && !word(o+68) && *slot==0xfe31c961 && word(o+32)==bulk;
        volatile uint32_t *setup=(volatile uint32_t *)(c+24);
        volatile uint32_t *pair=(volatile uint32_t *)0xf970;
        ok=ok && *setup==0xfe4cf2e1 && setup[1]==t && setup[2]==t+40 &&
           pair[0]==report[2] && pair[1]==57;
        if(ok)
        {
            class_pending=received=0;
            *setup=(uint32_t)class_ready;
            pair[1]=44;
            pair[0]=(uint32_t)desc;
            *slot=(uint32_t)out_ready;
        }
        sei(flags);
        if(ok)
        {
            int result=disk_send(dma);
            flags=cli();
            if (*slot==(uint32_t)out_ready) *slot=0xfe31c961;
            if(*setup==(uint32_t)class_ready) *setup=0xfe4cf2e1;
            if(pair[0]==(uint32_t)desc) { pair[0]=report[2]; pair[1]=57; }
            p[18]=*setup;
            p[19]=*slot;
            sei(flags);
            report[0]=0x494e0000+result;
        }
        fio_free(dma);
    }
}
#else
static void snapshot(void) {report[1]=disk_check();}
#endif
void rawprobe_run(uint32_t r[4])
{
    if(!pos) snapshot();
    if(pos<32) memcpy(r,report+pos,16);
    else memset(r,0,16);
    if(pos<32) pos+=4;
}
#ifdef HOST_TEST
int main(void) {uint32_t r[4];rawprobe_run(r);return r[1]!=COUNT_BLOCKS;}
#endif
#ifdef TEST_ARM
__asm__(".global _start\n_start:\n bl main\n mov r7,#1\n svc #0\n");
#endif
