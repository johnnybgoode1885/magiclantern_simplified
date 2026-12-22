/* Run the real capture loop with a two-frame endpoint. Check both the
 * handoff and the next slot, including timestamps and wakeups. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#define LJ_KG_MARGIN 3000
#include "lj_standby.h"
#define LJ_SEL_REC 46
#define LJ_GEOM_REC 123
#define RAW_ARMED 7
#define REMOTE_TAKE_REQUEST 2
#define REMOTE_TAKE_MS 13000u
#define RP_CAPTURE_ONLY 1
#define rp_now() clock_us
#define rp_elapsed(key,t) ((void)(t))
#define rp_add(key,t) ((void)(key),(void)(t))
#define RP_guard 0
#define RP_capture_with_writer 1
#define RP_capture_alone 2
#define RP_PUSH(...) ((void)0)
#define rp_cpu(a,b) ((void)0)
#define get_us_clock() clock_us
#define get_ms_clock() (clock_us/1000)
#define lj_shadow_base() table
#define lj_start_requested() (ml_rec_request && !RECORDING_H264)
#define LJ_W(a) geometry
#define LJ_P0 sel
#define lj_sample(s,w) ((void)(s),1)
#define row_sample(g,s,w) ((void)(g))
#define row_push(r,g,f) ((void)(g))
#define take_stop(...) 0
#define lj_kick_guard() ((void)0)
static unsigned now0,clock_us,table=1,geometry=LJ_GEOM_REC,sel[]={0,46};
static unsigned lj_ring[]={0x10000,0x20000},lj_scratch=0x30000,lj_nring=2;
static unsigned lj_cap_alive,lj_cap_run,ml_rec_request,RECORDING_H264,lj_canon_conflict;
static unsigned lj_captured,lj_encoded_next,lj_cap_sem,lj_ok[2],lj_tick[2],lj_stats[6],lj_source[2];
static unsigned lj_writing,lj_verify=1,lj_reused=1,rp_mode,rp_on,rp_cpu,rp_cap_signal;
static unsigned kicks,fail,notes,first,lj_kick_t;
static struct {unsigned ms,threshold;} policy;
static struct {uint32_t write_epoch,worker_start;} dummy,*rp=&dummy;
static struct row_grid {int valid;} lj_rows;
static void lj_exposure_note(unsigned f, unsigned t) {
    assert(f==notes++);
    if (!f) first=t-now0;
}
static int lj_kick_to(unsigned sb,unsigned base,uint32_t *off) {
    assert(sb==table && !RECORDING_H264);
    lj_kick_t=clock_us;
    if(base!=lj_scratch) assert(base==lj_ring[lj_captured]);
    kicks++;
    *off=1;
    clock_us+=40000;
    return kicks>fail;
}
static void give_semaphore(unsigned sem) {
    assert(sem==lj_cap_sem && lj_ok[lj_encoded_next]);
    if (++lj_encoded_next==2) lj_cap_run=0;
}
/* capture worker */
static void offer(int primed,int sound,int ram,int precapture,int advise,int lj_prewrite)
{
    /* offer decision */
}
static void run(unsigned start,unsigned delay,int immediate) {
    kicks=notes=lj_captured=lj_encoded_next=lj_first_ring=lj_scratch_count=0;
    now0=start;
    lj_ring_table=1;
    lj_ring_start=start+26000;
    lj_ring_end=start+52000;
    clock_us=lj_ring_end+delay;
    lj_cap_run=ml_rec_request=1;
    lj_capture_task(NULL);
    assert(!lj_cap_alive && lj_captured==2 && notes==2 && lj_first_ring==immediate);
    assert(lj_kick_t==lj_tick[1] && lj_source[0] && lj_source[1]);
    assert(lj_tick[1]-lj_tick[0]==(immediate ? 26000+delay : 40000));
    assert(lj_scratch_count==(immediate ? 0 : (!lj_reused||fail ? 2 : 1)));
    assert(kicks==(immediate ? 1 : 2+lj_scratch_count));
    assert(first==(immediate ? 52000 : 52000+delay+40000*(1+lj_scratch_count)));
}
int main(void) {
    (void)lj_preview_age; (void)lj_warm_tries; (void)lj_ready_edges;
    (void)lj_preview_step; (void)lj_preview_ready; lj_preview_reset();
    assert(!lj_preview.edges); (void)rp_cap_signal; (void)lj_source;
    for(unsigned mask=0;mask<128;mask++) {
        rp_on=mask&64;
        offer(!(mask&1),mask&2,mask&4,mask&8,mask&16,mask&32);
        assert(lj_offer_ring==(mask==0));
    }
    rp_on=0;
    offer(1,0,0,0,0,0);
    for(unsigned i=0;i<10000;i++) run(UINT32_MAX-i*101u,i%5000,i%5000<=3000);
    table=2;run(0,1,0);table=1;
    offer(0,0,0,0,0,0);run(0,1,0);
    fail=1;run(0,1,0);fail=0;
    lj_reused=0;offer(1,0,0,0,0,0);assert(!lj_offer_ring);run(0,1,0);
    RECORDING_H264=1;lj_cap_run=1;kicks=0;lj_capture_task(NULL);
    assert(!kicks && !ml_rec_request && lj_canon_conflict);
    printf("First ring slot, next slot, invalidation and timestamp wrap passed (10000 schedules)\n");
}
