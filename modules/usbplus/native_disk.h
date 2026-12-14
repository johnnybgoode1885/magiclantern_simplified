/* Experimental 5D4 1.3.3 only. Physical SD via an exclusive FSU handoff. Use only the SS pair.
 * One task owns class requests, command execution and recovery. */
#include "../usbstor/msc/native.h"
#ifdef DISK_FIXTURE
#include "disk_ram_rw.h"
#else
#include "camera_fs.h"
#include "disk_sd.h"
#include "cfs_exfat.h"
static struct bot disk_sensor;
static int disk_has_sensor;
static int cfs_capture(uint8_t *frame)
{
    uint32_t base,stamp,elapsed;
    return usb_capture_into(frame,0,&base,&stamp,&elapsed);
}
#define USB_MAX_LUN disk_has_sensor
#endif
#include "disk_rx.h"
#include "../usbpipe_probe/class.h"
static uint8_t disk_config[64] __attribute__((aligned(64)));
static volatile unsigned disk_commands, disk_result;

struct disk_link {
    uint32_t transport, bulk, setup, out, in, config;
};
#ifndef DISK_FIXTURE
#define DISK_WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))
#endif
static int disk_ptr(uint32_t p)
{
    return !(p&3) && p>=0x10000 && p<0x1ffff000;
}
static int disk_current(const struct disk_link *l)
{
    return DISK_WORD(0x416e4)==l->transport && DISK_WORD(0x98b8)==l->setup &&
        DISK_WORD(0x3c644)==l->out && DISK_WORD(0x3c63c)==l->in &&
        DISK_WORD(l->transport+68)==l->bulk && DISK_WORD(l->setup+28)==l->transport &&
        DISK_WORD(l->setup+32)==l->transport+40 && DISK_WORD(l->out+32)==l->bulk;
}
static int disk_capture(struct disk_link *l)
{
    l->transport=DISK_WORD(0x416e4);
    l->setup=DISK_WORD(0x98b8);
    l->out=DISK_WORD(0x3c644);
    l->in=DISK_WORD(0x3c63c);
    l->config=DISK_WORD(0xf970);
    if (!disk_ptr(l->transport) || !disk_ptr(l->setup) || !disk_ptr(l->out) ||
        !disk_ptr(l->in) || !disk_ptr(l->config)) return 0;
    l->bulk=DISK_WORD(l->transport+68);
    return disk_ptr(l->bulk) && disk_current(l) && DISK_WORD(0x9890)==2 &&
        DISK_WORD(0x9878)==1 && DISK_WORD(l->transport)==0xfe4cfa61 &&
        DISK_WORD(l->transport+64)==0x98b8 && DISK_WORD(l->bulk)==0x3c644 &&
        DISK_WORD(l->bulk+4)==0x3c63c && DISK_WORD(l->out+8)==0 &&
        DISK_WORD(l->in+8)==1 && DISK_WORD(l->out+72)==1024 &&
        DISK_WORD(l->in+72)==1024 && DISK_WORD(l->out+44)==0xfe31c935 &&
        DISK_WORD(l->in+44)==0xfe31c90b && DISK_WORD(l->out+28)==0xfe31c961 &&
        DISK_WORD(l->setup+24)==0xfe4cf2e1 && DISK_WORD(0xf974)==57 &&
        msc_config((const uint8_t *)(uintptr_t)l->config,57,disk_config,sizeof(disk_config))==44;
}
static int disk_claim(const struct disk_link *l)
{
    uint32_t irq=cli();
    int ok=disk_current(l) && DISK_WORD(l->out+28)==0xfe31c961 &&
        DISK_WORD(l->setup+24)==0xfe4cf2e1 && !DISK_WORD(l->out+68) &&
        !DISK_WORD(l->in+68) && !DISK_WORD(l->bulk+3272) &&
        DISK_WORD(0xf970)==l->config && DISK_WORD(0xf974)==57;
    if (ok)
    {
        class_pending=0;
        disk_rx_reset();
        DISK_WORD(l->setup+24)=(uint32_t)(uintptr_t)class_ready;
        DISK_WORD(l->out+28)=(uint32_t)(uintptr_t)out_ready;
        DISK_WORD(0xf974)=44;
        DISK_WORD(0xf970)=(uint32_t)(uintptr_t)disk_config;
    }
    sei(irq);
    return ok;
}
static void disk_release(const struct disk_link *l)
{
    uint32_t irq=cli();
    if (DISK_WORD(0xf970)==(uint32_t)(uintptr_t)disk_config)
    {
        DISK_WORD(0xf970)=l->config;
        DISK_WORD(0xf974)=57;
    }
    if (DISK_WORD(0x98b8)==l->setup && DISK_WORD(l->setup+24)==(uint32_t)(uintptr_t)class_ready)
        DISK_WORD(l->setup+24)=0xfe4cf2e1;
    if (DISK_WORD(0x3c644)==l->out && DISK_WORD(l->out+28)==(uint32_t)(uintptr_t)out_ready)
        DISK_WORD(l->out+28)=0xfe31c961;
    sei(irq);
}
/* FE353406 itself clears the VBUS shadow (0x9878). During our
 * deliberate disconnect the physical property may still be unknown.
 * usb_enter() keeps an actual unplug event latched until disk_poll
 * finishes. Never restart on unplug, shutdown or replaced pipes. */
static int disk_can_attach(const struct disk_link *l)
{
    return !usb_disconnect_pending && !ml_shutdown_requested &&
        !rawusb_stopping && disk_current(l);
}
static int disk_owned(const struct disk_link *l)
{
    return !disk_stop &&
#ifndef DISK_FIXTURE
        (disk_has_sensor || !lv) &&
#else
        !lv &&
#endif
        !RECORDING && disk_can_attach(l) &&
        DISK_WORD(l->out+28)==(uint32_t)(uintptr_t)out_ready &&
        DISK_WORD(l->setup+24)==(uint32_t)(uintptr_t)class_ready &&
        DISK_WORD(0xf970)==(uint32_t)(uintptr_t)disk_config;
}
static int disk_reply(struct bot *b,uint8_t *dma)
{
#ifndef DISK_FIXTURE
    int (*send)(unsigned,void*,unsigned,unsigned,unsigned*)=(void*)0xfe33e5e1;
#endif
    if (received!=31) return 0;
    __asm__ volatile("" ::: "memory");
#ifndef DISK_FIXTURE
    if (disk_has_sensor && disk_cbw[13]==1)
    {
        disk_cbw[13]=0;
        b=&disk_sensor;
    }
#endif
    if (bot_out(b,disk_cbw,31)!=31) return 0;
    if (b->phase==BOT_OUT)
    {
        unsigned bytes=disk_collected;
        if (!bytes || bytes!=b->residue || bytes!=disk_expected ||
            bot_out(b,disk_payload,bytes)!=(int)bytes) return 0;
    }
    else if (disk_expected) return 0;
    /* Re-arm before sending the CSW: the host may issue a new CBW as
     * soon as the packet is on the wire, before send() returns. */
    uint32_t irq=cli();
    disk_rx_reset();
    sei(irq);
    while (b->phase==BOT_IN || b->phase==BOT_CSW)
    {
        unsigned done=0;
        int n=bot_in(b,dma,32768);
        if (n<0 || send(0x3c63c,dma,n,0,&done) || done!=(unsigned)n) return 0;
    }
    return b->phase==BOT_CBW;
}
static void disk_loop(struct disk_link *l,struct bot *b,uint8_t *dma)
{
    uint32_t start=get_ms_clock(), last=start;
    unsigned progress=~0u;
    while (disk_owned(l) && usb_cable_in())
    {
#ifndef DISK_FIXTURE
        if (!disk_has_sensor)
        {
            struct sd_export *owner=b->media.opaque;
            if (usb_service==USB_CAMERA_FS)
                owner=((struct ex_view*)b->media.opaque)->real.opaque;
            if(!sd_owned(owner)) {disk_result=10;break;}
        }
#endif
        if (class_pending)
        {
            if (class_pending==2)
            {
                uint32_t irq=cli();
                disk_rx_reset();
                progress=~0u;
#ifndef DISK_FIXTURE
                if(disk_has_sensor)bot_reset(&disk_sensor);
#endif
                sei(irq);
            }
            if (!serve_class(b,dma)) {disk_result=5; break;}
        }
        else if (received)
        {
            if (DISK_WORD(0x9890)!=2 || !disk_reply(b,dma))
            {disk_result=6; break;}
            disk_commands++;
            last=get_ms_clock();
            progress=~0u;
            if (b->removed) break;
        }
        else if (disk_expected && disk_collected!=progress)
        {
            progress=disk_collected;
            last=get_ms_clock();
        }
        else if ((disk_expected && get_ms_clock()-last>5000) ||
                 (!disk_commands && get_ms_clock()-start>10000))
        {disk_result=7; break;}
        else msleep(10);
    }
}
/* Canon's queued disconnect/connect requests. These can only be used
 * when no PTP transaction is outstanding. Never reset a physical port
 * from a PTP callback. */
static void disk_worker(void *unused)
{
    (void)unused;
    struct disk_link l;
    struct bot b;
    disk_commands=0;
    disk_packets=disk_max_packet=disk_rx_error=0;
    disk_written=disk_verified=0;
    disk_result=1;
    uint8_t *dma=fio_malloc(32768);
#ifdef DISK_FIXTURE
    uint8_t *image=fio_malloc(DISK_RX_LIMIT);
#else
    struct sd_export sd={0};
    int camera_fs=usb_service==USB_CAMERA_FS;
    uint8_t *image=fio_malloc(camera_fs?DISK_RX_LIMIT:32768);
    uint8_t *allocation=NULL,*frame=NULL;
    disk_has_sensor=0;
    if(camera_fs && usb_stream_ready())
    {
        allocation=fio_malloc(CFS_BYTES+63u);
        if(allocation)
        {
            frame=UNCACHEABLE((void*)(((uintptr_t)allocation+63u)&~(uintptr_t)63u));
            struct bot_medium m={image,CFS_SECTORS,sensor_read,NULL,NULL};
            disk_has_sensor=bot_init(&disk_sensor,&m);
        }
    }
#endif
    disk_payload=fio_malloc(DISK_RX_LIMIT);
    if (dma && disk_payload && image &&
#ifdef DISK_FIXTURE
        disk_ram_open(&b,image) &&
#else
        (!lv || disk_has_sensor) && (!disk_has_sensor || cfs_open(&b,image,frame)) &&
#endif
        !disk_stop && !usb_disconnect_pending &&
        usb_cable_in() && !RECORDING && disk_capture(&l))
    {
        disk_result=2;
        if (disk_claim(&l))
        {
#ifndef DISK_FIXTURE
            void (*detach)(void)=(void*)0xfe353407;
            void (*attach)(void)=(void*)0xfe35301f;
#endif
            disk_result=3;
            detach();
            msleep(400);
#ifndef DISK_FIXTURE
            disk_result=8;
            int ready=disk_has_sensor;
            if(!ready && disk_owned(&l) && !lv)
            {
                /* The exFAT view uses only the start of the unused tree
                 * arena. Keep SD readback separate from its metadata. */
                uint8_t *check=camera_fs?image+65536:image;
                ready=sd_open(&sd,&b,check,dma);
                if(ready && camera_fs)
                {
                    disk_result=11;
                    ready=ex_open(&b,(struct cfs *)(void*)image,sd.first);
                }
            }
            if (ready && disk_owned(&l))
#else
            if (disk_owned(&l))
#endif
            {
                attach();
                disk_result=0;
                disk_loop(&l,&b,dma);
                if (disk_can_attach(&l) && usb_cable_in())
                {
                    detach();
                    msleep(400);
                }
            }
#ifndef DISK_FIXTURE
            if (camera_fs && !disk_result && b.removed && !usb_disconnect_pending &&
                !ml_shutdown_requested && disk_written==disk_verified)
            {
                int next=cfs_next(image);
                if(next>=0) usb_last_service=next;
            }
            if (sd.released && !sd_close(&sd)) disk_result=9;
#endif
            disk_release(&l);
            if (disk_can_attach(&l))
            {
                attach();
                msleep(400);
            }
        }
    }
    uint32_t irq=cli();
    uint8_t *payload=disk_payload;
    disk_payload=NULL;
    sei(irq);
    if (payload) fio_free(payload);
#ifndef DISK_FIXTURE
    disk_has_sensor=0;
    if(allocation)fio_free(allocation);
#undef USB_MAX_LUN
#endif
    if (image) fio_free(image);
    if (dma) fio_free(dma);
    disk_state=DISK_DONE;
}
#ifndef DISK_FIXTURE
#undef DISK_WORD
#endif
