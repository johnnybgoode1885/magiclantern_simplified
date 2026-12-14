/* EOS 5D4 1.3.3, SD only. FSU slot 1 disappears on unmount.
 * The independent SD pointer stays live. Never use a saved dump pointer. */
#include "../usbstor/msc/bot.h"
struct sd_export {
    uint32_t dev, sectors, first;
    uint8_t *check;
    int released, fault;
};
#ifndef SD_FIXTURE
#define SD_WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define sd_mounted() (((int (*)(const char *))0xfe494fa5)("B:/"))
#define sd_release() (((int (*)(unsigned))0xfe231b37)(1))
#define sd_restore() (((int (*)(unsigned,unsigned,unsigned))0xfe231693)(1,0,0))
#define sd_get ((unsigned (*)(uint32_t,void *,uint32_t,uint32_t))0xfe273321)
#define sd_put ((unsigned (*)(uint32_t,const void *,uint32_t,uint32_t))0xfe2734e3)
#endif
static int sd_driver(uint32_t d)
{
    return d>=0x10000 && d<0x1ffff000 && !(d&3) && SD_WORD(0x9444)==d &&
        SD_WORD(d)==0xfe273321 && SD_WORD(d+4)==0xfe2734e3 && SD_WORD(d+40)==512;
}
static int sd_owned(struct sd_export *s)
{
    return s->released && !s->fault && !SD_WORD(0x4c44c) && sd_driver(s->dev) &&
        SD_WORD(s->dev+96)==s->sectors && !ml_shutdown_requested && !lv && !RECORDING;
}
static int sd_flush(void *ctx)
{
    /* No pending software cache. Each write waits for readback. */
    return sd_owned(ctx) && disk_written==disk_verified;
}
static int sd_read(void *ctx,uint32_t pos,uint8_t *buf,uint32_t n)
{
    struct sd_export *s=ctx;
    if (!sd_owned(s) || !n || pos>=s->sectors || n>s->sectors-pos ||
        sd_get(s->dev,buf,pos,n)!=n || !sd_owned(s)) s->fault=1;
    return !s->fault;
}
static int sd_write(void *ctx,uint32_t pos,const uint8_t *buf,uint32_t n)
{
    struct sd_export *s=ctx;
    /* Leave the partition table and pre-partition gap intact. */
    if (!n || pos<s->first || pos>=s->sectors || n>s->sectors-pos) return 0;
    while (n)
    {
        unsigned part=n>64?64:n;
        if (!sd_owned(s) || usb_disconnect_pending || sd_mounted() ||
            sd_put(s->dev,buf,pos,part)!=part) {s->fault=1;return 0;}
        disk_written+=part;
        if (!sd_read(s,pos,s->check,part) || memcmp(s->check,buf,part*512))
        {s->fault=1;return 0;}
        disk_verified+=part;
        pos+=part; buf+=part*512; n-=part;
    }
    return 1;
}
static uint32_t sd_le(const uint8_t *p)
{
    return p[0]|p[1]<<8|p[2]<<16|(uint32_t)p[3]<<24;
}
static int sd_close(struct sd_export *s)
{
    if (!s->released) return 1;
    s->released=0;
    if (ml_shutdown_requested || !sd_driver(s->dev)) return 0;
    if (!SD_WORD(0x4c44c) && sd_restore()) return 0;
    msleep(300);
    for (int i=0;i<200 && !sd_mounted();i++) msleep(20);
    return sd_mounted() && SD_WORD(0x4c44c)==s->dev;
}
static int sd_open(struct sd_export *s,struct bot *b,uint8_t *check,uint8_t *dma)
{
    uint32_t d=SD_WORD(0x4c44c);
    if (!sd_driver(d) || !sd_mounted() || (SD_WORD(d+120)&255) || SD_WORD(d+160)) return 0;
    s->dev=d; s->check=check; s->sectors=SD_WORD(d+96); s->first=SD_WORD(d+100);
    if (!s->first || s->first>=s->sectors ||
        sd_get(d,dma,0,1)!=1 || dma[510]!=85 || dma[511]!=170 ||
        sd_le(dma+454)!=s->first || sd_le(dma+458)!=s->sectors-s->first ||
        sd_get(d,dma+512,s->first,1)!=1 || dma[1022]!=85 || dma[1023]!=170 ||
        sd_release()) return 0;
    s->released=1;
    msleep(250);
    for (int i=0;i<25 && sd_mounted();i++) msleep(20);
    if (sd_mounted() || !sd_read(s,0,check,1) ||
        !sd_read(s,s->first,check+512,1) || memcmp(dma,check,1024)) return 0;
    const struct bot_medium m={s,s->sectors,sd_read,sd_write,sd_flush};
    return bot_init(b,&m);
}
