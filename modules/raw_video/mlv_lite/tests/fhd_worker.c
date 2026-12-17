/* Host replay of the production worker. Drive both pointer reads and time. */
#include <string.h>
#define typeof __typeof__
#define MAX(a,b) ((a)>(b)?(a):(b))
#define cli() 0
#define sei(x) ((void)(x))
#define take_stop(...) 0
#define copy_compare(report,n,b,p,c) ((void)(b),(void)(p),(void)(c))
#define copy_probe(src,w,h) ((void)(src),(struct copy_sample){0})
struct copy_sample { unsigned data; };
#define RECORDING_H264_STARTED (RECORDING_H264==2)
static int ml_only=1, ml_rec_request=1, RECORDING_H264, raw4k_half_rate, fhd_witness;
static struct { int ms,threshold; } policy;
static struct { int skipped; } fhd_report;
static struct fhd_ring fhd_ring;
enum { A=0x1000000,B=0x1800000 };
enum { GAP, JITTER, FROZEN, ZERO_CURSOR, LONG_COPY, WITHDRAW_RESERVE, WITHDRAW_COPY,
       STUCK_RESERVE, STUCK_COPY, FOREIGN_CURSOR, NO_CHANNEL, COMPANION_STOP };
static unsigned scenario, n, mock_us, transfers, returned, releases;
static int srm_held;
static uint32_t shadow, live_cursor;
#define get_us_clock() mock_us
#define get_ms_clock() (mock_us/1000u)
static unsigned shamem_read(unsigned reg) { return reg==FHD_EDMAC+8 ? shadow : FHD_GEOMETRY; }
static void srm_release_all(void) { assert(!returned); returned++; srm_held=0; }

/* ownership */

static unsigned reaped;
static char status[64];
static void fhd_free_all(void)
{
    assert(!fhd_capture_alive && !fhd_copy_pending());
    if (srm_held) srm_release_all();
    reaped++;
}

static void supervisor(void)
{
    /* One supervisor iteration, including the branch that defers release. */
    #define msleep(ms) assert((ms)==20)
    do {
        /* retire */
    } while (0);
    #undef msleep
}

static void pause_copy(void)
{
    assert(fhd_copy_waiting && !fhd_stalled(249));
    mock_us=250000;
    int recording=1, srm_pending_seen=1;
    #define srm_pending() 0
    /* service */
    #undef srm_pending
    assert(fhd_retiring && !recording && !ml_rec_request && !fhd_capture_run);
    supervisor();
    assert(fhd_retiring && !reaped);
}

static int hpcopy_reserve(int *channel)
{
    assert(fhd_copy_slot<0);
    *channel=1;
    if (scenario==WITHDRAW_RESERVE || scenario==STUCK_RESERVE)
    {
        fhd_return_srm();
        assert(returned==1);
        if (scenario==STUCK_RESERVE) pause_copy();
    }
    return scenario==NO_CHANNEL;
}

static int xdmac_copy_sync(int channel,void *dst,void *src,unsigned size)
{
    assert(channel==1 && size==FHD_BYTES && fhd_copy_slot>=0 && !returned);
    assert((uintptr_t)dst==fhd_ring.addr[fhd_copy_slot]);
    assert((uintptr_t)src==(shadow|0x40000000u));
    transfers++;
    mock_us+=scenario==LONG_COPY ? 80000 : 15000;
    if (scenario==ZERO_CURSOR) live_cursor=0;
    if (scenario==FOREIGN_CURSOR) live_cursor=B+3*FHD_BYTES;
    if (scenario==WITHDRAW_COPY || scenario==STUCK_COPY)
    {
        assert(fhd_copy_pending());
        fhd_return_srm();
        assert(!returned);
        if (scenario==STUCK_COPY) pause_copy();
    }
    return 0;
}
static void hpcopy_release(int channel) { assert(channel==1); releases++; }
static void msleep(unsigned ms)
{
    n++;
    if (scenario==COMPANION_STOP && n==1)
    {
        /* Writer still blocked. Canon has stopped, LV still produces B. */
        RECORDING_H264=0;
        mock_us=40000;
        shadow=B; live_cursor=B+FHD_BYTES;
    }
    else if (scenario==GAP && n==1) mock_us=80000;
    else if (scenario==JITTER && n<=2)
    {
        mock_us=n==1 ? 61000 : 84000;
        shadow=n==1 ? B : A;
        live_cursor=shadow+FHD_BYTES;
    }
    else if (scenario==FROZEN && n<80) mock_us+=ms*1000;
    else fhd_capture_run=0;
}

/* capture worker */

int main(void)
{
    for (scenario=0;scenario<=COMPANION_STOP;scenario++)
    {
        n=mock_us=transfers=returned=releases=fhd_base_count=0;
        fhd_poll_count=reaped=0;
        ml_only=scenario!=COMPANION_STOP;
        RECORDING_H264=ml_only?0:2;
        ml_rec_request=ml_only;
        shadow=A; live_cursor=A+FHD_BYTES;
        raw4k_half_rate=scenario==JITTER;
        srm_held=1;
        fhd_ring_reset(&fhd_ring);
        assert(fhd_ring_add(&fhd_ring,0x48000000,1));
        assert(fhd_ring_add(&fhd_ring,0x49000000,1));
        memset((void *)fhd_stats,0,sizeof(fhd_stats));
        fhd_capture_run=1;
        fhd_capture_task();
        int stalled=scenario==STUCK_RESERVE || scenario==STUCK_COPY;
        assert(fhd_retiring==stalled);
        supervisor();
        assert(reaped==(unsigned)stalled && !fhd_retiring);
        assert(!lj_engine_dead && fhd_dma_us_total>=fhd_dma_us_max);
        assert(!fhd_capture_alive && !fhd_copy_waiting && fhd_copy_slot<0);
        assert(fhd_ring_queued(&fhd_ring)==(int)fhd_stats[1]);
        if (scenario==GAP || scenario==JITTER)
        {
            assert(fhd_stats[0]==3 && transfers==2 && fhd_stats[1]==2);
            assert(fhd_stats[2]==(scenario==GAP));
        }
        else if (scenario==COMPANION_STOP)
            assert(!fhd_capture_run && n==1 && transfers==1 && fhd_stats[1]==1);
        else if (scenario==FROZEN) assert(transfers==1 && fhd_stats[1]==1);
        else if (scenario==NO_CHANNEL) assert(!transfers && !releases && fhd_stats[4]==1);
        else
        {
            assert(!fhd_stats[1] && releases==1);
            if (scenario==WITHDRAW_RESERVE || scenario==STUCK_RESERVE)
                assert(!transfers && returned);
            else if (scenario==WITHDRAW_COPY || scenario==STUCK_COPY)
            {
                assert(returned==(unsigned)stalled && transfers==1);
                if (!stalled) fhd_return_srm();
                assert(returned==1);
            }
            else assert(fhd_stats[3]==1);
        }
    }
    puts("FHD worker: gaps, half rate, stall, invalid cursor and SRM interleavings passed");
}
