/* Host event replay. rawbench.py supplies the recorder's LJ_* constants. */
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include "../modules/raw_video/mlv_lite/fhd_lj_store.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function" /* unrelated Huffman register helpers */
#include "../modules/raw_video/mlv_lite/lj_budget.h"
#pragma GCC diagnostic pop

#define NEVER UINT64_MAX
#define AREAS 32

int main(void)
{
    unsigned count, areas, cap, overhead, encode, capture;
    double speed, fps;
    if (scanf("%u%u%u%u%u%lf%lf%u",&count,&areas,&cap,&overhead,&encode,&speed,&fps,&capture)!=8 ||
        !count || !areas || areas>AREAS || !encode || !(speed>0 && fps>0)) return 1;
    uint32_t lo[AREAS], hi[AREAS], cursor=4096;
    for (unsigned i=0;i<areas;i++)
    {
        unsigned bytes;
        if (scanf("%u",&bytes)!=1 || !bytes || bytes>(1024u<<20)) return 1;
        lo[i]=cursor;
        cursor+=bytes;
        if (cursor<=lo[i]) return 1;
        hi[i]=cursor;
    }
    struct lj_place p={0,lo[0],0};
    struct lj_record q[LJ_QMAX];
    unsigned scratch[LJ_RING_MAX], cost[LJ_RING_MAX];
    uint64_t ready[LJ_RING_MAX];
    /* The log holds at most 40 slow calls. Read penalties separately
     * from incoming sizes because drops change the output ordinal. */
    unsigned slow[40], penalty[40], events, event=0;
    if (scanf("%u",&events)!=1 || events>40) return 1;
    for (unsigned i=0;i<events;i++)
        if (scanf("%u%u",&slow[i],&penalty[i])!=2 || slow[i]>=count ||
            (i && slow[i]<=slow[i-1])) return 1;
    unsigned put=0, get=0, tail=0, head=0, batch=0;
    unsigned calls=0, largest=0, peak=0, ring_peak=0, lost=0, first_loss=0;
    uint64_t arrival=0, encoded=NEVER, written=NEVER, now=0, blocked=0, volume=0;
    unsigned frame=0;
    while (frame<count || put!=get || tail!=head)
    {
        uint64_t next=arrival<encoded ? arrival : encoded;
        if (written<next) next=written;
        if (put!=get && encoded==NEVER && ready[get%LJ_RING_MAX]>now &&
            ready[get%LJ_RING_MAX]<next) next=ready[get%LJ_RING_MAX];
        if (next==NEVER) return 2; /* no segment can fit a reservation */
        if (put!=get && encoded==NEVER && ready[get%LJ_RING_MAX]<=now) blocked+=next-now;
        now=next;
        /* A completed transfer releases its whole span. A simultaneous
         * encoder completion frees its input before the next capture. */
        if (now==written)
        {
            tail+=batch;
            written=NEVER;
        }
        if (now==encoded)
        {
            unsigned size=scratch[get++%LJ_RING_MAX];
            uint32_t end=(p.dma+size+3)&~3u;
            q[head++%LJ_QMAX]=(struct lj_record){p.pos,p.dma,size,end,0,0};
            p.pos=end;
            if (head-tail>peak) peak=head-tail;
            encoded=NEVER;
        }
        if (now==arrival)
        {
            unsigned size, delay, extra;
            if (scanf("%u%u%u",&size,&delay,&extra)!=3 || !size || size>LJ_OUTMAX) return 1;
            if (put-get==LJ_RING_MAX)
            {
                if (!lost++) first_loss=frame;
            }
            else
            {
                ready[put%LJ_RING_MAX]=now+capture;
                cost[put%LJ_RING_MAX]=encode+extra;
                scratch[put++%LJ_RING_MAX]=size;
            }
            if (put-get>ring_peak) ring_peak=put-get;
            if (delay)
            {
                /* Interrupt an active write or hold service while idle. */
                if (written==NEVER) { written=now; batch=0; }
                written+=delay*1000ull;
            }
            arrival=++frame<count ? (uint64_t)llround(frame*1e6/fps) : NEVER;
        }
        if (encoded==NEVER && get!=put && ready[get%LJ_RING_MAX]<=now && head-tail<LJ_QMAX &&
            lj_room(&p,lo,hi,areas,head==tail?0:q[tail%LJ_QMAX].hdr,32,LJ_ALIGN,LJ_OUTMAX))
            encoded=now+cost[get%LJ_RING_MAX];
        if (written==NEVER && head!=tail)
        {
            unsigned area=0;
            uint32_t start=q[tail%LJ_QMAX].hdr, bytes;
            while (area<areas && start>=hi[area]) area++;
            if (area==areas) return 3;
            /* Host experiment: shorten a transfer while the
             * encoder has at least two outstanding capture slots. */
            int pressure=put-get>=2;
            unsigned limit=cap==UINT32_MAX ? (pressure ? 2 : 2*LJ_RUN_MAX)
                                            : cap ? cap : 2*LJ_RUN_MAX;
            unsigned budget=cap ? 16u<<20 : budget_bytes(head-tail);
            batch=lj_span(q,LJ_QMAX-1,tail,head-tail<limit?head-tail:limit,hi[area],budget,&bytes);
            if (!batch) return 3;
            if (batch>largest) largest=batch;
            calls++;
            volume+=bytes;
            written=now+overhead+(uint64_t)ceil(bytes/speed);
            while (event<events && slow[event]<tail+batch) written+=penalty[event++];
        }
    }
    if (tail+lost!=count) return 4;
    printf("{\"saved\":%u,\"dropped\":%u,\"first_drop\":",tail,lost);
    if (lost) printf("%u",first_loss); else printf("null");
    printf(",\"peak_ring\":%u,\"peak_queue\":%u,\"blocked_us\":%llu,"
           "\"write_calls\":%u,\"max_batch\":%u,\"bytes\":%llu,\"finish_us\":%llu}\n",
           ring_peak,peak,(unsigned long long)blocked,calls,largest,
           (unsigned long long)volume,(unsigned long long)now);
    return 0;
}
