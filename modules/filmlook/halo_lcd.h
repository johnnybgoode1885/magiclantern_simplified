#pragma once
#include "halation.h"
extern struct semaphore *winsys_sem;
extern uint32_t ml_refresh_display_needed;
static struct halo_map *halo;
static unsigned halo_last,halo_frame;

/* The LCD must show a finished look, through the panel or the tables. */
static int halo_ready(void) {
    if(burn_busy) return 0;                             /* the movie itself has the marks */
    if((unsigned)halation>3 || (!halation && grain<=0 && !motion_kind) || hdmi_code || monochrome || bypass || load_request) return 0;
    if(!lcd_only) return files_ready && view(0)==MOVIE;
    return applied>=0 && applied_mode==MOVIE && !settling &&
        restore_state==IDLE && shortcut_ready==READY && active(0)==MOVIE &&
        panel_matches(current_matrix);
}

static unsigned halo_source(void) {
    /* Same completed Imac1 descriptor and address allowlist as USB webcam. */
    unsigned p=RD(0x3c938);
    if(RD(0x3c8e4)!=0x43414d49 || RD(0x3c8e8)!=0x07000001 ||
       RD(0x3c8f0)!=13 || RD(0x3c940)!=0x08040200 || RD(0x3c950)!=0x3c934) return 0;
    return p==0x41678800 || p==0x417a4800 || p==0x418d0800?p:0;
}

#ifndef HALO_SURFACE
#define HALO_SURFACE() (*(const uint32_t *volatile *)0xfdf8)
#define HALO_LCD(m) ((uint32_t *)(uintptr_t)(m)[1])
#define HALO_INPUT(p) ((const volatile uint32_t *)(uintptr_t)(p))
#endif
static void halo_submit(int show) {
    struct semaphore *sem=winsys_sem;
    if(hdmi_code || !sem || take_semaphore(sem,10)) return;
    /* Same internal RGBA surface as the USB backdrop. Check under lock. */
    const uint32_t *m=HALO_SURFACE();
    if(!hdmi_code && IS_ML_PTR(m) && !((uintptr_t)m&3) && m[0]==0x5652414d &&
       m[1]==0x03911d00 && !m[2] && m[3]==0x05040100 && m[4]==960 && m[5]==540) {
        if(halo_paint(halo,HALO_LCD(m),show))
            ml_refresh_display_needed=1;
    }
    give_semaphore(sem);
}

static void halo_update(void) {
    unsigned p=halo_ready()?halo_source():0;
    if(p && zebra_should_run()) {status="Turn Global Draw off";p=0;}
    if(!p) {
        halo_frame=0;
        if(halo && halo->visible) halo_submit(0);
        if(halo && !halo->visible && (!enabled || (!halation && grain<=0 && !motion_kind))) {free(halo);halo=NULL;}
        return;
    }
    unsigned now=get_ms_clock();
    if(halo_frame && (now-halo_last<75 || (p==halo_frame && now-halo_last<120))) return;
    unsigned since=now-halo_last;
    halo_last=now;
    halo_frame=p;
    if(!halo) {
        halo=malloc(sizeof(*halo));
        if(!halo) {halation=grain=motion_kind=0;NotifyBox(2000,"Halation, grain: no memory");return;}
        memset(halo,0,sizeof(*halo));
        grain_noise(halo->noise);
    }
    int level=halation;
    if((unsigned)level>3 || halo_source()!=p) return;
    halo_sample(halo,HALO_INPUT(p));
    if(halo_source()!=p) {
        if(halo->visible) halo_submit(0);
        return;
    }
    if(level) halo_compute(halo,level);
    else memset(halo->alpha,0,sizeof(halo->alpha));
    int kind=(unsigned)motion_kind<MOTIONS?motion_kind:0;
    halo->motion.ms=since;
    motion_step(&halo->motion,kind,motion_wear);
    int g=motion_grain(kind,grain<0?0:grain>GRAIN_MAX?GRAIN_MAX:grain,halo->motion.wear);
    if(g!=halo->grain) {grain_bands(halo->up,halo->down,g);halo->grain=g;}
    halo->gray=own.gray;
    if(halo_ready() && halo_source() && !zebra_should_run()) halo_submit(1);
    else if(halo->visible) halo_submit(0);
}
