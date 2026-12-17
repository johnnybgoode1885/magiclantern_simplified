/* Synthetic producer. All storage is local to this process. */
#include <stdio.h>
#include <stdint.h>
#include <assert.h>
#include "fhd_lj_geometry.h"
#define FHD_PERIOD_US 40000
#define LJ_KG_MARGIN 3000
#define LJ_KG_AFTER 8000
#define LJ_RSLOT ((unsigned)LJ_INPUT_STRIDE)
#define LJ_SEL_REC 46
#define LJ_GEOM_REC 123
#define LJ_EDMAC 0xd0026400u
#define MIN(a,b) ((a)<(b)?(a):(b))
#define MAX(a,b) ((a)>(b)?(a):(b))
#include "lj_standby.h"
static uint32_t lj_resync_at,lj_resync_n,lj_kd_cur,lj_job_ts,lj_gap_n,lj_gap_min,lj_kd_skip,lj_kd_n,lj_kd_max;
static uint32_t lj_kick_t,lj_e_last,lj_ke_hist[21],lj_gap_hist[22],lj_kd_tight,lj_sel_bad,lj_sel_bad_val,lj_torn;
static uint32_t lj_enabled_ms,lj_attempts,lj_selected,lj_reused,lj_save_raw_on,lj_cap_run,ml_rec_request=1;
static uint32_t regs[8],sel[]={0,46},clock_us,duration,drive_start,driving,sim_wait;
static uint32_t mixed,accepted_mixed,lj_engine_dead,extra,stuck,slow_until,no_progress;
static uint32_t lj_ring[]={0x5000000};
#define LJ_P0 sel
#define lj_shadow_base() 1u
#define rp_on 0
#define rp_add(key,value) ((void)(value))
#define lj_start_requested() ml_rec_request
#define get_us_clock() (++clock_us)
#define get_ms_clock() (clock_us/1000u)
#define msleep(ms) (clock_us+=(ms)*1000u)
#define call(a,b) (sel[1]=46)
#define lj_enable_save_raw() (lj_enabled_ms=get_ms_clock(),lj_save_raw_on=regs[4]=1)
#define lj_wait_live_preview(ms) (clock_us+=sim_wait,1)
static uint32_t *reg(uint32_t a) {
    if(a==LJ_EDMAC) {
        if(stuck || slow_until>clock_us) regs[0]=1;
        else if(slow_until) { slow_until=0; regs[0]=0; }
        return regs;
    }
    if(a==LJ_EDMAC+8) return regs+1;
    if(a==1+0x26410) return regs+2;
    if(a==1+0x26408) return regs+3;
    if(a==0xb7f8) return regs+4;
    if(a==0xd0058c08) return regs+5;
    return regs+6;
}
#define LJ_W(a) (*reg(a))
static uint32_t produced(uint32_t t) {
    return t/40000*duration + MIN(duration,t%40000);
}
static void lj_e_poll(void) {
    if(!regs[0] || no_progress)return;
    if(!driving){
        drive_start=clock_us;driving=regs[1];
        mixed=(drive_start%40000)!=0 && drive_start%40000<duration;
    }
    uint32_t progress=produced(clock_us)-produced(drive_start);
    regs[1]=driving+(uint64_t)LJ_CAPTURE_BYTES*MIN(duration,progress)/duration+extra;
}
/* ACTUAL */
static int lj_kick_to(uint32_t sb,uint32_t b,uint32_t *off) {
    driving=0;
    int ok=transfer(sb,b,off);
    if(ok && mixed) accepted_mixed++;
    return ok;
}
/* PRIME */
int main(void) {
    (void)lj_preview_step; (void)lj_enabled_ms;
    (void)lj_resync_n; (void)lj_kd_skip; (void)lj_kd_n; (void)lj_kd_tight;
    (void)lj_sel_bad; (void)lj_sel_bad_val; (void)lj_torn;
    (void)lj_ready_edges; (void)lj_preview_age; (void)lj_attempts;
    (void)lj_first_ring; (void)lj_scratch_count;
    /* One launch every 250 us through a 40 ms period. The three active
     * intervals are inputs to the model, not inferred hardware timings. */
    for(duration=16000;duration<=32000;duration+=8000) {
        for(unsigned warm=0;warm<=1;warm++){
            unsigned n=0,fast=0,success=0,retries=0,ring=0,lo=~0u,hi=0;
            uint64_t sum=0;
            for(unsigned phase=0;phase<40000;phase+=250){
                clock_us=1000000+phase;
                uint32_t t0=clock_us;
                lj_standby=warm;lj_resync_at=0;lj_torn=0;
                lj_save_raw_on=regs[4]=warm;
                regs[2]=123;regs[3]=0x2000000;regs[5]=1;
                sim_wait=40000-phase;
                lj_preview=(struct lj_preview){1,1,get_ms_clock(),2};
                n++;
                if(!lj_prime_canon())continue;
                fast+=lj_reused; retries+=lj_warm_tries>1;
                clock_us+=10000;
                if(!lj_prime_ring())continue;
                clock_us+=1000;
                lj_offer_ring=lj_reused;
                ring+=lj_ring_fresh(clock_us,1);
                success++;
                unsigned elapsed=clock_us-t0;
                sum+=elapsed;
                lo=MIN(elapsed,lo); hi=MAX(elapsed,hi);
            }
            assert(!accepted_mixed && success==n && (!warm || fast>0));
            printf("active_us=%u standby=%u starts=%u ready=%u retry=%u completed=%u ring_eligible=%u through_ring_us min=%u mean=%lu max=%u mixed_accepted=%u\n",duration,warm,n,fast,retries,success,ring,lo,(unsigned long)(sum/success),hi,accepted_mixed);

        }
    }

    /* The shadow remains correct while real DMA runs past the frame. */
    duration=16000; clock_us=2000000; extra=256; lj_cap_run=1;
    assert(!lj_kick_to(1,lj_ring[0],NULL) && !ml_rec_request && !regs[0]);
    assert(!lj_engine_dead);
    /* Canon moved on before priming. Refuse takeover without quarantining. */
    lj_cap_run=0; extra=0; regs[3]=0x2000000; regs[0]=1;
    regs[1]=regs[3]-4; ml_rec_request=1;
    assert(!lj_kick_to(1,regs[3],NULL) && !ml_rec_request && !lj_engine_dead);
    assert(regs[0] && regs[1]==regs[3]-4);
    regs[1]=regs[3]+LJ_RSLOT; ml_rec_request=1;
    assert(!lj_kick_to(1,regs[3],NULL) && !ml_rec_request && !lj_engine_dead && regs[0]);
    /* After submission, even the next slot's first byte is foreign. */
    regs[1]=lj_ring[0]+LJ_RSLOT; ml_rec_request=1;
    assert(!lj_stop_capture(lj_ring[0],NULL,1) && regs[0] && lj_engine_dead && !ml_rec_request);
    regs[1]=lj_ring[0]-4; regs[0]=1; ml_rec_request=1; lj_engine_dead=0;
    assert(!lj_stop_capture(lj_ring[0],NULL,1) && regs[0] && lj_engine_dead && !ml_rec_request);
    /* Delayed idle, a timed-out kick with an acknowledged stop, then a failed stop. */
    regs[1]=lj_ring[0]; lj_engine_dead=0; ml_rec_request=1;
    slow_until=clock_us+6000;
    assert(lj_stop_capture(lj_ring[0],NULL,1) && !lj_engine_dead && lj_idle_max_us>=6000);
    no_progress=1; lj_cap_run=1;
    assert(!lj_kick_to(1,lj_ring[0],NULL) && !lj_engine_dead && !regs[0]);
    stuck=1; clock_us=UINT32_MAX-10000;
    assert(!lj_stop_capture(lj_ring[0],NULL,1) && lj_engine_dead && !ml_rec_request);
    assert(lj_idle_max_us>=FHD_PERIOD_US && lj_idle_max_us<FHD_PERIOD_US+2000);
    puts("LJ92 oversize, takeover, slot boundary, delayed idle and stuck stop passed");
}
