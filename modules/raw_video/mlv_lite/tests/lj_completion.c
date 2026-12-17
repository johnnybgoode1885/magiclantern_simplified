/* Exercise the real Set/Start/wait/Stop path with a synthetic relay. */
#include <string.h>
#define MIN(a,b) ((a)<(b)?(a):(b))
#define MAX(a,b) ((a)>(b)?(a):(b))
#define rp_on 0
#define rp_now() 0u
#define rp_add(k,x) ((void)(x))
#define rp_elapsed(k,x) ((void)(x))
#define lj_wait_ready_phase(p,t,u) (*(p)=0x20,1)
#define lj_launch_current(t) ((void)(t),1)
#define lj_matches_raster(p,n,w,h) 1
#define lj_dht_matches(p,n,t) 1
#define lj_white_mismatch(p,n,b,a) 0
#define LJ_HUFF_DHT 3
static struct { struct rp_failure current_failure; } profile,*rp=&profile;
static uint32_t rp_callback, lj_slots[8], lj_done_count, lj_sem=1, lj_writing, lj_in_job;
static uint32_t lj_phase_miss,lj_start_ph,lj_last_rise,lj_job_e1,lj_job_ts,lj_cap_alive=1;
static uint32_t lj_e_last,lj_kick_t,lj_spurious,lj_nerr,lj_errlog[8][3],lj_white_retries;
static uint32_t lj_ok_k,lj_ok_n,lj_fk,lj_fn,lj_okph[12],lj_fph[12],lj_e1ok[24],lj_e1f[24];
static uint32_t lj_kok[18],lj_kf[18],lj_prev_ts,lj_skips,lj_last_failed,lj_skip_after_fail;
static uint32_t lj_stall_writing,lj_stall_idle,lj_engine_dead,lj_huff_error,ml_rec_request;
static uint32_t lj_last_unpack_us,lj_last_cbr_us,lj_last_stop_us;
static uint32_t clock_us,relay,wakes,starts,stops,mode;
static uint8_t output[4096];
enum { GOOD, NO_SOI, NO_EOI, ERROR_RECORD, BAD_ADDRESS, MISSING, DUPLICATE, LATE, STILL_REGISTERED, EARLY };
static uint32_t get_us_clock(void) { return ++clock_us; }
static void give_semaphore(unsigned sem) { assert(sem==1); wakes++; }
static unsigned take_semaphore(unsigned sem,unsigned ms)
{
    assert(sem==1);
    if (!wakes) { clock_us+=ms*1000; return 1; }
    wakes--;
    return 0;
}
static uint32_t LJ_W(uint32_t address)
{
    if (address==0xa054) return relay;
    assert(address==0x61001000 || address==0x61001004);
    return address==0x61001000 ? sizeof(output) : mode==ERROR_RECORD;
}
static void (*callback)(uint32_t,uint32_t);
static void set(void *args,void (*cb)(uint32_t,uint32_t))
{
    callback=cb; relay=1;
    if (mode==EARLY) cb(0,0x61001000);
}
static void start(void)
{
    starts++;
    output[0]=0xff; output[1]=mode==NO_SOI ? 0 : 0xd8;
    output[4094]=0xff; output[4095]=mode==NO_EOI ? 0 : 0xd9;
    if (mode!=MISSING && mode!=LATE) callback(0,mode==BAD_ADDRESS ? 0x80001000 : 0x21001000);
}
static void stop(void)
{
    stops++;
    if (mode==DUPLICATE || mode==LATE) callback(0,0x61001000);
    relay=mode==STILL_REGISTERED;
}

/* completion helpers */

static uint32_t attempt(uint32_t *us, struct lj_trace *job)
{
    uint32_t unpack=0, *unpack_shadow=&unpack;
    uintptr_t out_uc=(uintptr_t)output;
    void *args=NULL;
    wakes=0;
    /* encoder dispatch */
}

int main(void)
{
    assert(lj_completion_record(0x1000) && lj_completion_record(0x7ffffff4));
    assert(!lj_completion_record(0x3ffffff8) && !lj_completion_record(0x1001));
    assert(!lj_completion_record(0) && !lj_completion_record(0xc0001000));
    for (mode=GOOD;mode<=EARLY;mode++)
    {
        unsigned test=mode, us=0;
        starts=stops=lj_engine_dead=0;
        ml_rec_request=1;
        lj_done_count=UINT32_MAX;
        struct lj_trace job={0};
        unsigned size=attempt(&us,&job);
        assert(!lj_job_ts && !lj_white_retries && !lj_last_unpack_us);
        assert(lj_last_cbr_us==job.wait && lj_last_stop_us==job.stop);
        assert(!lj_in_job && stops==1 && starts==(mode!=EARLY));
        assert(size==(mode==GOOD ? sizeof(output) : 0));
        if (mode<=ERROR_RECORD)
        {
            assert(!lj_engine_dead && ml_rec_request && us<LJ_STALL_US);
            mode=GOOD;
            assert(attempt(&us,NULL)==sizeof(output) && stops==2 && !lj_engine_dead);
            mode=test;
        }
        else assert(lj_engine_dead && !ml_rec_request);
    }
    assert(lj_spurious==4 && lj_nerr==1);
    assert(lj_ok_k+lj_ok_n>=4 && lj_fk+lj_fn==lj_stall_idle+lj_stall_writing);
    assert(lj_skip_after_fail<=lj_skips);
    puts("LJ92 malformed frame retry, invalid record, timeout and callback ordering passed");
}
