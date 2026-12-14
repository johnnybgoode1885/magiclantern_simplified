/* Exercise the real worker against isolated synthetic pipe tables. */
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
#include "../../usbstor/msc/bot.c"
#define DISK_FIXTURE
#define TEST_RECEIVE
#define fio_malloc malloc
#define fio_free free
#define DISK_DONE 3
static uint32_t mem[0x50000/4];
#define DISK_WORD(a) mem[(a)/4]
static unsigned disk_state,disk_stop,usb_disconnect_pending,ml_shutdown_requested;
static unsigned rawusb_stopping,lv,RECORDING,ticks,step,scenario,attaches,detaches;
static unsigned cli(void){return 0;}
static void sei(unsigned irq){assert(!irq);}
static int usb_cable_in(void){return DISK_WORD(0x9878)!=0;}
static uint32_t get_ms_clock(void){return ticks;}
static void msleep(unsigned n);
static void attach(void)
{
    assert(!usb_disconnect_pending && !DISK_WORD(0x9878));
    DISK_WORD(0x9878)=1;
    attaches++;
}
static void detach(void)
{
    assert(DISK_WORD(0x9878));
    DISK_WORD(0x9878)=0;
    detaches++;
    if(scenario==6) usb_disconnect_pending=1;
    if(scenario==7) disk_stop=1;
}
static const uint8_t *incoming;
static int fake(uint32_t pipe,void *p,unsigned n)
{
    if (incoming) {assert(pipe==0x3c644); memcpy(p,incoming,n); return 0;}
    assert(pipe==0x3c644 && n==31);
    uint8_t cmd[31]={'U','S','B','C',7,0,0,0,0,2,0,0,128,0,10,40};
    cmd[20]=33;cmd[23]=1;
    memcpy(p,cmd,31);
    return 0;
}
static int write_ep0(unsigned h,void *p,unsigned n,unsigned *done)
{
    assert(h==0x98b8 && n==1 && !*(uint8_t *)p);
    *done=n;return 0;
}
static int status(unsigned h){assert(h==0x98b8);return 0;}
static int stall_ep0(unsigned h){(void)h;abort();}
static int send(unsigned h,void *data,unsigned n,unsigned z,unsigned *done)
{
    assert(h==0x3c63c && !z);
    if (incoming) {*done=n;assert(n==13 && !memcmp(data,"USBS",4) && !((uint8_t *)data)[12]);return 0;}
    if(n==512) assert(!memcmp(data,"5D4 RAM disk",12));
    else assert(n==13 && !memcmp(data,"USBS",4));
    *done=n;
    return scenario==4;
}
/* The worker only consumes the pointer and size. Layout validation
 * against the five camera profiles is covered by usbstor/tests/native.c. */
static const unsigned char cfg[57] = {[0]=9, [1]=2, [2]=57, [13]=3};
#define MSC_SS_SUM 0xc73e2cdau
#include "../native_disk.h"
static void msleep(unsigned n)
{
    ticks+=n;
    if(n!=10 || scenario==2)return;
    assert(DISK_WORD(0xf974)==44);
    switch(step++){
        case 0: class_pending=1;break;
        case 1: class_pending=2;break;
        case 2: out_ready(0,31);break;
        default: if(scenario==3) usb_disconnect_pending=1; else disk_stop=1;
    }
}
static void test_write(void)
{
    struct bot b;
    uint8_t *image=malloc(DISK_RX_LIMIT);
    uint8_t *dma=malloc(32768);
    uint8_t *src=malloc(DISK_RX_LIMIT);
    disk_payload=malloc(DISK_RX_LIMIT);
    assert(src && dma && image && disk_payload && disk_ram_open(&b,image));
    for(unsigned i=0;i<DISK_RX_LIMIT;i++) src[i]=(uint8_t)(i^(i>>10));
    unsigned sizes[]={512,1024,1536,65536,131072,DISK_RX_LIMIT};
    for(unsigned j=0;j<sizeof(sizes)/sizeof(sizes[0]);j++)
    {
        unsigned n=sizes[j],count=n/512,sector=2880-count;
        uint8_t cmd[31]={'U','S','B','C',7,0,0,0,n,n>>8,n>>16,0,0,0,10,42};
        cmd[19]=sector>>8;cmd[20]=sector;cmd[22]=count>>8;cmd[23]=count;
        incoming=cmd; out_ready(0,31);
        assert(!received && disk_expected==n);
        for(unsigned off=0;off<n;off+=1024)
        {
            incoming=src+off;
            assert(!received);
            out_ready(0,n-off<1024?n-off:1024);
        }
        assert(received==31 && disk_reply(&b,dma));
        assert(!memcmp(image+sector*512,src,n) && disk_verified==disk_written);
    }
    uint8_t bad[31]={'U','S','B','C',7,0,0,0,0,4,0,0,0,0,10,42};
    incoming=bad; out_ready(0,31); out_ready(0,512);
    assert(received==~0u && disk_rx_error==513);
    disk_rx_reset();
    bad[11]=1;out_ready(0,31);
    assert(received==~0u);
    disk_rx_reset();
    incoming=NULL;free(src);free(image);free(dma);free(disk_payload);disk_payload=NULL;
    puts("WRITE(10) 512 to 1474560 bytes, immediate data, odd tails and size rejection passed");
}
int main(void)
{
    test_write();
    for(scenario=0;scenario<8;scenario++)
    {
        ticks=0xffffff00;step=attaches=detaches=disk_stop=usb_disconnect_pending=0;
        memset(mem,0,sizeof(mem));
        unsigned t=0x10000,c=0x11000,b=0x12000,o=0x13000,a=0x14000;
        DISK_WORD(0x416e4)=t;DISK_WORD(t)=0xfe4cfa61;DISK_WORD(t+64)=0x98b8;
        DISK_WORD(t+68)=b;DISK_WORD(b)=0x3c644;DISK_WORD(b+4)=0x3c63c;
        DISK_WORD(0x98b8)=c;DISK_WORD(0x3c644)=o;DISK_WORD(0x3c63c)=a;
        DISK_WORD(0x9890)=2;DISK_WORD(0x9878)=1;
        DISK_WORD(c+28)=t;DISK_WORD(c+32)=t+40;DISK_WORD(o+32)=b;
        DISK_WORD(a+8)=1;DISK_WORD(o+72)=DISK_WORD(a+72)=1024;
        DISK_WORD(o+44)=0xfe31c935;DISK_WORD(a+44)=0xfe31c90b;
        DISK_WORD(o+28)=0xfe31c961;DISK_WORD(c+24)=0xfe4cf2e1;
        DISK_WORD(0xf970)=(uintptr_t)cfg;DISK_WORD(0xf974)=57;
        if(scenario==1) DISK_WORD(o+68)=1;
        if(scenario==5) DISK_WORD(0x9890)=1;
        disk_worker(NULL);
        assert(disk_state==DISK_DONE && DISK_WORD(0xf970)==(uintptr_t)cfg && DISK_WORD(0xf974)==57);
        assert(DISK_WORD(o+28)==0xfe31c961 && DISK_WORD(c+24)==0xfe4cf2e1);
        assert(disk_commands==(scenario==0 || scenario==3));
        unsigned expected[]={0,2,7,0,6,1,3,3};
        assert(disk_result==expected[scenario]);
        unsigned starts[]={2,0,2,1,2,0,0,1};
        assert(attaches==starts[scenario]);
        assert(detaches==attaches+(scenario==6));
        assert(usb_cable_in()==(scenario!=6));
    }
    puts("Disk owner, busy rejection, idle timeout, detach, failed IN and fallback passed");
}
