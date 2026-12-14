#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <assert.h>
#include "../../usbstor/msc/bot.c"
#define SD_FIXTURE
static volatile uint32_t disk_written, disk_verified;
#define D 0x10000
static unsigned mem[0x50000/4],ml_shutdown_requested,lv,RECORDING,usb_disconnect_pending;
#define SD_WORD(a) mem[(a)/4]
static unsigned busy,corrupt,writes;
static uint8_t disk[256*512],check[32768],dma[32768],data[129*512];
static int sd_mounted(void){return !!SD_WORD(0x4c44c);}
static int sd_release(void){if(!busy)SD_WORD(0x4c44c)=0;return 0;}
static int sd_restore(void){SD_WORD(0x4c44c)=D;return 0;}
static void msleep(unsigned n){(void)n;}
static unsigned sd_get(unsigned d,void *buf,unsigned p,unsigned n)
{
    assert(d==D && n && p<256 && n<=256-p);
    memcpy(buf,disk+p*512,n*512);return n;
}
static unsigned sd_put(unsigned d,const void *buf,unsigned p,unsigned n)
{
    assert(!sd_mounted() && d==D && p>=8 && n<=64 && p+n<=256);
    memcpy(disk+p*512,buf,n*512);writes++;
    if(corrupt) disk[p*512]^=1;
    return n;
}
#include "../disk_sd.h"
int main(void)
{
    SD_WORD(0x9444)=SD_WORD(0x4c44c)=D;
    SD_WORD(D)=0xfe273321;SD_WORD(D+4)=0xfe2734e3;
    SD_WORD(D+40)=512;SD_WORD(D+96)=256;SD_WORD(D+100)=8;
    disk[510]=disk[4606]=85;disk[511]=disk[4607]=170;
    disk[454]=8;disk[458]=248;
    struct bot b;
    struct sd_export s={0};
    busy=1;assert(!sd_open(&s,&b,check,dma) && sd_close(&s));busy=0;
    assert(sd_open(&s,&b,check,dma) && !sd_mounted());
    assert(!sd_write(&s,7,data,1) && !sd_write(&s,255,data,2) && !sd_write(&s,0xffffffff,data,2));
    memset(data,42,sizeof(data));
    assert(sd_write(&s,127,data,129) && writes==3 && sd_flush(&s));
    assert(!memcmp(disk+127*512,data,sizeof(data)));
    corrupt=1;assert(!sd_write(&s,10,data,1) && !sd_flush(&s) && s.fault);
    assert(!sd_write(&s,9,data,1) && writes==4 && sd_close(&s) && sd_mounted());
    s=(struct sd_export){0};
    assert(sd_open(&s,&b,check,dma));sd_restore();
    assert(!sd_write(&s,8,data,1) && writes==4 && sd_close(&s));
    puts("SD release, bounds, split I/O, corruption latch, ownership loss, remount passed");
}
