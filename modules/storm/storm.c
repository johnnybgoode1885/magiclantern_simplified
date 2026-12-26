#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "propvalues.h"
#include "tasks.h"
#include "mem.h"
#include "fio-ml.h"
#include "timer.h"
#include "zebra.h"
#include <string.h>

extern int hpcopy_reserve(int *channel);
extern int hpcopy_release(int channel);
extern int xdmac_copy_sync(int channel,void *dst,void *src,unsigned int size);
extern int display_is_on(void);
#include "capture.h"
#include "window.h"

enum run_state { EMPTY, WAIT_LV, CAPTURING, FROZEN, SAVING };
static volatile int state, cancel, manual, busy, swallow;
static int lightning;
static volatile uint32_t pressed;
static void *allocation[SLOTS];
static uint8_t *frame[SLOTS];
static struct storm_window ring;
static const char *volatile message="Off";
static char filename[40];
static volatile unsigned accepted;

static void discard(void) {
    for(unsigned i=0;i<SLOTS;i++) {
        if(allocation[i]) fio_free(allocation[i]);
        allocation[i]=frame[i]=NULL;
    }
    state=EMPTY;
}
static int valid(void) {
    return !ml_shutdown_requested && !cancel && !lv_paused && display_is_on() &&
        display_idle() && usb_stream_ready();
}
static void acquire(void *arg) {
    int auto_trigger=lightning;
    uint32_t previous=0;
    memset(&ring,0,sizeof(ring));
    accepted=0;
    for(int k=0;k<100 && !valid() && !cancel && !ml_shutdown_requested;k++) msleep(100);
    if(!valid()) { message="Need FHD 25p";goto out; }
    for(unsigned i=0;i<SLOTS;i++) {
        if(!valid() || GetFreeMemForAllocateMemory()<(int)USB_STREAM_BYTES+8*1024*1024) {
            message="Check LV / memory";goto out;
        }
        allocation[i]=fio_malloc(USB_STREAM_BYTES+64);
        if(!allocation[i]) {message="Low memory";goto out;}
        frame[i]=UNCACHEABLE(((uintptr_t)allocation[i]+63u)&~63u);
    }
    state=CAPTURING;
    unsigned start=get_ms_clock();
    message="Priming";
    /* a trigger just before the deadline still gets its last frame */
    while(valid() && (ring.marked || manual || (unsigned)get_ms_clock()-start<30000)) {
        uint32_t base,stamp,cost;
        unsigned dest=ring.next;
        if(!usb_capture_into(frame[dest],previous,&base,&stamp,&cost) || !valid()) {
            message="Copy refused";goto out;
        }
        previous=base;
        int jump=auto_trigger && flash(&ring,(const uint16_t *)frame[dest]);
        int ready=commit_frame(&ring,stamp,cost,base,jump || (manual && (int32_t)(stamp-pressed)>=0));
        if(ready<0) {message="Timing gap";goto out;}
        accepted++;
        if(ready) {
            message="Frozen in RAM";
            state=FROZEN;
            NotifyBox(2200,"Burst in RAM: %d frames. Shoot > Pre-capture",ring.count);
            busy=0;
            return;
        }
        if(accepted==(auto_trigger?7:PRE)) {
            message="Ready";
            NotifyBox(1200,auto_trigger?"Lightning ready / SET":"Ready: press SET");
        }
    }
    message=cancel?"Cancelled":"Expired / LV exit";
out:
    discard();
    busy=0;
}

/* Separate, explicit save after capture. A partial file is never reported
 * as complete and the caller may retry while the RAM window remains frozen. */
static void write_burst(void *arg) {
    uint32_t *meta=fio_malloc(512);
    int ok=0;
    if(!meta) goto done;
    header(&ring,meta);
    for(unsigned n=0;n<64 && !cancel && !RECORDING && !ml_shutdown_requested;n++) {
        uint32_t size=0;
        snprintf(filename,sizeof(filename),"ML/B%07x.BST",((unsigned)get_ms_clock()+n)&0xfffffff);
        if(!FIO_GetFileSize(filename,&size)) continue;
        FILE *f=FIO_CreateFile(filename);
        if(!f) break;
        ok=FIO_WriteFile(f,meta,512)==512;
        for(unsigned i=0;ok && i<ring.count;i++)
            ok=!cancel && !ml_shutdown_requested && !RECORDING &&
                FIO_WriteFile(f,frame[(ring.first+i)%SLOTS],USB_STREAM_BYTES)==USB_STREAM_BYTES;
        FIO_CloseFile(f);
        ok=ok && !FIO_GetFileSize(filename,&size) && size==512+ring.count*USB_STREAM_BYTES;
        break;
    }
    fio_free(meta);
done:
    if(ok) {message=filename;discard();}
    else {message="Failed, kept RAM";state=FROZEN;}
    busy=0;
}
static MENU_SELECT_FUNC(arm_now) {
    if(busy || state!=EMPTY || RECORDING) return;
    cancel=manual=0;busy=1;state=WAIT_LV;message="Close menu";
    if((int32_t)task_create("storm_lv",0x1c,0x3000,acquire,NULL)<=0) {
        state=EMPTY;busy=0;message="Task failed";
    }
}
static MENU_SELECT_FUNC(save_now) {
    if(busy || state!=FROZEN || RECORDING) return;
    state=SAVING;busy=1;message="Writing";
    if((int32_t)task_create("storm_save",0x1e,0x3000,write_burst,NULL)<=0) {
        state=FROZEN;busy=0;message="Task failed";
    }
}
static MENU_SELECT_FUNC(clear_now) {
    cancel=1;
    if(!busy && state==FROZEN) {discard();message="Discarded";}
}
static MENU_UPDATE_FUNC(report) {
    MENU_SET_VALUE("%s",message);
    MENU_SET_HELP("%u captured. 4 before, trigger, 1 after. 30 s timeout.",accepted);
}
static unsigned keys(unsigned key) {
    if(key==MODULE_KEY_UNPRESS_SET && swallow) {swallow=0;return 0;}
    if(state!=CAPTURING || gui_menu_shown() || !lv || RECORDING) return 1;
    if(key==MODULE_KEY_PRESS_SET) {
        if(!manual) {pressed=get_us_clock();manual=1;}
        swallow=1;return 0;
    }
    if(key==MODULE_KEY_MENU) cancel=1;
    return 1;
}
static struct menu_entry entries[]={{
    .name="Pre-capture",.update=report,
    .children=(struct menu_entry[]){
        {.name="Trigger",.priv=&lightning,.max=1,.choices=CHOICES("SET","Lightning + SET")},
        {.name="Arm",.select=arm_now,.help="Close menu. Stock FHD 25p, recording off. SET triggers."},
        {.name="Save burst",.select=save_now,.help="Write frozen frames to a new ML/Bxxxxxxx.BST file."},
        {.name="Cancel / discard",.select=clear_now,.help="Free RAM without saving."},
        {.name="Status",.update=report,.icon_type=IT_ALWAYS_ON},MENU_EOL,
    }
}};
static unsigned init_module(void) {
    if(!is_camera("5D4","1.3.3")) return 1;
    menu_add("Shoot",entries,COUNT(entries));return 0;
}
static unsigned stop_module(void) {
    cancel=1;
    while(busy) msleep(20);
    discard();menu_remove("Shoot",entries,COUNT(entries));return 0;
}
MODULE_INFO_START()
    MODULE_INIT(init_module)
    MODULE_DEINIT(stop_module)
MODULE_INFO_END()
MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS,keys,0)
MODULE_CBRS_END()
