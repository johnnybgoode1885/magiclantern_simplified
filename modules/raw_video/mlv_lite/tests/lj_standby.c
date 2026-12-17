/* check_recording.py injects the recorder functions at the marker below.
 * Simulate only the inputs and completion events, never MMIO or DryOS. */
#include <stdint.h>
#include <stdio.h>
#include <assert.h>
#define LJ_KG_MARGIN 3000
#define LJ_SEL_REC 46
#define LJ_GEOM_REC 123
#include "lj_standby.h"
static unsigned sel[2]={0,46}, saved, valid=1, active=1, enabled, clock_ms=1000, kicks, fail;
static unsigned lj_enabled_ms, lj_reused, lj_attempts, lj_selected, lj_save_raw_on;
static unsigned table=1, event=1, live=1, lj_kick_t, lj_resync_at, syncs, torn, cancel;
static unsigned geometry=LJ_GEOM_REC, target=0x20000, lj_ring[]={0x40000,0x50000};
static unsigned ml_rec_request,session_active,lv=1,lv_paused,lv_movie_select=2;
static int RECORDING,ml_shutdown_requested,sensor_cleaning,review_mode,browse_request;
static int lj_cap_alive,lj_enc_alive,srm_held,srm_late=-1,srm_release_errors,lj_engine_dead;
static struct { int job_state; } lens_info;
#define LJ_P0 sel
#define LJ_W(a) ((a)==0xb7f8?saved:(a)==0xd0058c08?live:(a)==table+0x58c08?event:(a)==table+0x26410?geometry:target)
#define lj_shadow_base() table
#define lj_start_requested() (active && !RECORDING)
#define lj_wait_live_preview(t) valid
#define lj_lv_restart_allowed() valid
#define movie_is_fhd25() 1
#define lj_geom_ready() (geometry==LJ_GEOM_REC)
#define get_ms_clock() clock_ms
#define get_us_clock() (clock_ms*1000u)
#define msleep(ms) do {clock_ms+=(ms); if(cancel) active=0;} while (0)
#define call(n,v) (sel[1]=LJ_SEL_REC)
#define lj_enable_save_raw() (enabled++,lj_enabled_ms=clock_ms,lj_save_raw_on=saved=1)
#define lj_disable_save_raw() (lj_save_raw_on=saved=0)
static void lj_kick_guard(void) {
    if (lj_resync_at) { syncs++; lj_resync_at=0; }
}
static int lj_kick_to(unsigned sb, unsigned b, uint32_t *p) {
    assert(sb==table && (b==target || b==lj_ring[0]) && active && !RECORDING);
    lj_kick_t=get_us_clock();
    if(p) *p=100;
    kicks++;
    if (torn) { torn--; lj_resync_at=1; return 0; }
    return kicks>fail;
}
/* recorder functions */
static void swap(void) {
    event=3-event; clock_ms+=40; lj_standby_poll();
}
static void ready(void) {
    lj_preview_reset();
    clock_ms+=500;
    for (int i=0;i<6;i++) swap();
    assert(lj_preview_ready(&lj_preview,table,clock_ms) && saved && lj_save_raw_on);
}
int main(void) {
    for (int i=0;i<20;i++) { clock_ms+=20; lj_standby_poll(); }
    assert(!enabled && !kicks);
    ready();
    assert(enabled==1 && !kicks);
    unsigned t=clock_ms;
    assert(lj_prime_canon() && lj_reused && enabled==1 && clock_ms==t && lj_warm_tries==1);
    assert(!lj_preview.table);
    assert(lj_ready_edges==2 && !lj_preview_age && !lj_scratch_count && !lj_first_ring);
    ready(); t=clock_ms; torn=1;
    assert(lj_prime_canon() && lj_reused && clock_ms==t && lj_warm_tries==2 && syncs==1);
    ready(); t=clock_ms; torn=2;
    assert(lj_prime_canon() && !lj_reused && clock_ms-t==450 && lj_warm_tries==2);
    ready(); t=clock_ms; saved=0;
    assert(lj_prime_canon() && !lj_reused && clock_ms-t==400);
    ready(); t=clock_ms; sel[1]=8;
    assert(lj_prime_canon() && !lj_reused && clock_ms-t==450);
    ready(); t=clock_ms; fail=kicks+1;
    assert(lj_prime_canon() && !lj_reused && clock_ms-t==450 && lj_attempts==1);
    ready(); clock_ms+=81; t=clock_ms;
    assert(lj_prime_canon() && !lj_reused && clock_ms-t==400);
    ready(); table++;
    assert(lj_prime_canon() && !lj_reused);
    ready(); t=clock_ms; fail=kicks+100;
    assert(!lj_prime_canon() && lj_attempts==6 && clock_ms-t==700);
    fail=0;
    unsigned k=kicks;
    active=0;assert(!lj_prime_canon() && k==kicks);
    valid=0;active=1;assert(!lj_prime_canon() && k==kicks);
    valid=1;cancel=1;assert(!lj_prime_canon() && k==kicks);
    cancel=0;active=1;
    ready();target|=0x80000000u;assert(!lj_prime_canon() && k==kicks);target=0x20000;
    ready();geometry=0;
    assert(!lj_prime_canon() && k==kicks);geometry=LJ_GEOM_REC;
    ready();review_mode=1;swap();assert(!saved && !lj_preview.table);review_mode=0;
    int *guards[]={&RECORDING,&ml_shutdown_requested,&sensor_cleaning,&review_mode,&browse_request,
                   &lj_cap_alive,&lj_enc_alive,&srm_held,&srm_release_errors,&lens_info.job_state};
    for (unsigned i=0;i<sizeof(guards)/sizeof(*guards);i++) {
        *guards[i]=1; swap();swap();assert(!saved);*guards[i]=0;
    }
    srm_late=0;swap();swap();assert(!saved);srm_late=-1;
    lj_standby=0;swap();swap();assert(!saved);lj_standby=1;
    ml_rec_request=1;swap();swap();assert(!saved);ml_rec_request=0;
    lv=0;swap();swap();assert(!saved);lv=1;
    saved=1;unsigned prior=enabled;swap();swap();assert(enabled==prior && !lj_save_raw_on);
    saved=0;ready();lv_paused=1;swap();assert(!lj_preview.table && !lj_save_raw_on);lv_paused=0;
    lj_preview=(struct lj_preview){table,1,UINT32_MAX-30,1};
    assert(lj_preview_step(&lj_preview,table,2,5) && lj_preview_ready(&lj_preview,table,10));
    assert(!lj_preview_step(&lj_preview,table,2,91) && !lj_preview_ready(&lj_preview,table,91));
    assert(!lj_preview_step(&lj_preview,table,0,92));
    torn=1;prior=syncs;
    assert(lj_prime_ring() && syncs==prior+1);
    assert(!lj_ring_fresh(lj_ring_end,table));
    lj_offer_ring=1;
    assert(lj_ring_fresh(lj_ring_end+3000,table) && !lj_ring_fresh(lj_ring_end+3001,table));
    assert(!lj_ring_fresh(lj_ring_end,table+1));
    lj_ring_end=UINT32_MAX-10;lj_ring_start=lj_ring_end-38000;
    assert(lj_ring_fresh(1,table) && !lj_ring_fresh(2000,table));
    active=0;k=kicks;assert(!lj_prime_ring() && k==kicks);
    puts("LJ92 standby, fresh edges, cold fallback, resync, cancellation and handoff passed");
}
