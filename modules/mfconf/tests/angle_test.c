/* Run the module's real poll and switch code with a synthetic Canon property bus. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "labels.inc"
#define ANGLE_TEST
#define COUNT(x) (sizeof(x)/sizeof((x)[0]))
#define LVMS_ENABLE_MOVIE 2
#define SHOOTMODE_M 3
#define PROP_SHUTTER 0x80000005u
#define NOT_RECORDING (!canon_rec && !raw_rec)
#define RECORDING (!NOT_RECORDING)
static int canon_rec, raw_rec, ml_shutdown_requested, sensor_cleaning, gui_state;
static int lv_movie_select=2, shooting_mode=3, lv_5d4=1, lv_paused, video_mode_crop;
static int video_mode_hdr, video_mode_hdr_request=-1, icu_uilock;
static int menu, half, job, raw_busy, blocked, warnings, inject;
static struct { unsigned raw_shutter, shutter, job_state; } lens_info;
static unsigned fps=25000, tick, writes, last;
static int is_movie_mode(void) { return lv_movie_select==2; }
static int gui_menu_shown(void) { return menu; }
static int get_halfshutter_pressed(void) { return half; }
static int job_state_ready_to_take_pic(void) { return !job; }
static unsigned planned_fps(void) { return fps; }
static uint32_t get_ms_clock(void) { return tick; }
static int busy(void) { return raw_busy; }
static int (*angle_raw_busy)(void)=busy;
static int prop_request_change_allowed(unsigned id)
{
    assert(id==PROP_SHUTTER);
    if (inject && --inject==0) raw_rec=1;
    return !blocked;
}
static void prop_request_change(unsigned id, const void *data, unsigned length)
{
    assert(id==PROP_SHUTTER && length==4 && NOT_RECORDING && !menu && !blocked);
    last=*(const unsigned *)data;
    writes++;
}
static void NotifyBox(int time, const char *msg) { assert(time>0 && msg); warnings++; }
#include "../angle_control.h"
#define EMBEDDED_TEST
#include "exposure_test.c"

static void tv(unsigned n)
{
    lens_info.raw_shutter=n;
    lens_info.shutter=values_shutter[n-15];
}
static void run(unsigned ms) { tick+=ms; angle_poll(); }

int main(void)
{
    assert(!exposure_test(values_shutter));
    const unsigned rates[]={23980,24000,25000,29970,50000,59940,100000,119880};
    const unsigned expected[]={50,50,50,60,100,125,200,250};
    for(unsigned i=0;i<COUNT(rates);i++)
    {
        for(unsigned j=0;j<COUNT(target_angles);j++)
        {
            struct angle_plan p=angle_lock_plan(rates[i],target_angles[j],values_shutter);
            assert(p.tv && dial_index(p.tv)>=0 && p.den>=movie_min_den(rates[i]) && p.den<=4000);
            if(j==2) assert(p.den==expected[i]);
            /* Independently compare error to every eligible third stop. */
            for(unsigned n=88;n<=152;n++)
            {
                int den=values_shutter[n-15];
                if (dial_index(n)<0 || den<(int)movie_min_den(rates[i])) continue;
                long a=3600L*rates[i]/10-(long)target_angles[j]*p.den*100;
                long b=3600L*rates[i]/10-(long)target_angles[j]*den*100;
                assert((int64_t)(a<0?-a:a)*den <= (int64_t)(b<0?-b:b)*p.den);
            }
        }
    }
    assert(!angle_lock_plan(0,1800,values_shutter).tv);
    assert(!angle_lock_plan(12345,1800,values_shutter).tv);
    assert(angle_lock_plan(24000,1800,values_shutter).angle10==1728);
    assert(angle_lock_plan(59940,1800,values_shutter).angle10==1726);

    tv(104);run(1000);assert(!writes);
    menu=1;angle_toggle_lock();run(500);assert(angle_enabled && !writes);
    menu=0;tick=UINT32_MAX-100;run(0);run(399);assert(!writes);
    run(1);assert(last==101 && writes==1);
    run(950);assert(writes==1 && angle_enabled);
    tv(last);run(20);run(500);assert(angle_ctrl.phase==ANGLE_MATCH && writes==1);
    fps=50000;run(10);run(390);fps=59940;run(10);run(399);assert(writes==1);
    run(1);assert(writes==2 && last==112);tv(last);run(10);run(100);
    fps=25000;light_index=2; /* Lighting belongs to the planner. */
    int *guards[]={&canon_rec,&raw_rec,&menu,&half,&job,&raw_busy,&sensor_cleaning,
        &gui_state,&lv_paused,&video_mode_crop,&video_mode_hdr,&icu_uilock,&blocked};
    for(unsigned i=0;i<COUNT(guards);i++)
    {
        run(500);*guards[i]=1;run(401);run(500);*guards[i]=0;
        assert(writes==2 && angle_enabled);
    }
    lv_5d4=0;run(800);lv_5d4=1;video_mode_hdr_request=0;run(800);
    video_mode_hdr_request=-1;lens_info.job_state=1;run(800);lens_info.job_state=0;
    lens_info.shutter=0;run(800);tv(112);assert(writes==2);
    run(0);inject=1;run(400);assert(writes==2);raw_rec=0;
    angle_raw_busy=NULL;run(0);run(400);assert(writes==3 && last==101);
    tv(last);run(1);run(100);angle_index=5;run(1);run(400);assert(last==109 && writes==4);
    /* Canon ignores the write. Never retry or issue compensating Tv. */
    run(1000);run(5000);assert(!angle_enabled && angle_fault && warnings==1 && writes==4);
    angle_toggle_lock();run(10);assert(angle_enabled && !angle_fault);
    angle_toggle_lock();run(500);assert(!angle_enabled && writes==4);
    angle_toggle_lock();run(10);shooting_mode=0;run(500);assert(!angle_enabled);
    angle_toggle_lock();assert(!angle_enabled);shooting_mode=3;
    angle_toggle_lock();run(10);lv_movie_select=1;run(500);assert(!angle_enabled);
    lv_movie_select=2;angle_toggle_lock();run(10);ml_shutdown_requested=1;run(500);
    assert(!angle_enabled && writes==4);
    ml_shutdown_requested=0;
    angle_toggle_lock();run(0);run(400);assert(writes==5);
    tv(last);run(10);assert(angle_ctrl.phase==ANGLE_VERIFY);
    tv(101);run(50);run(940);assert(!angle_enabled && angle_fault && writes==5);
    angle_toggle_lock();run(0);run(400);assert(writes==6);
    fps=50000;run(1000);run(399);assert(writes==6);
    run(1);assert(last==117 && writes==7);
    tv(last);run(10);run(100);assert(angle_ctrl.phase==ANGLE_MATCH);
    puts("Angle lock: 56 plans, FPS changes, target change, idle gates, readback, timeout and clock wrap passed");
    return 0;
}
