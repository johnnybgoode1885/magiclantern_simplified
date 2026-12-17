#ifndef FHD_PROFILE_H
#define FHD_PROFILE_H
/* One producer per stream. No locks, I/O or allocation in the hot path.
 * Only read after all workers have drained. Unsigned deltas tolerate wrap. */
#define RP_LIMIT 384
#include "lj_wait.h"
struct rp_capture { uint32_t frame, at, kick, check, ok; };
struct rp_encode { uint32_t frame, at, alloc, total, engine, ready, callback, stop, bytes, depth, attempts; };
struct rp_write { uint32_t frame, at, duration, bytes, depth, frames, ok; };
enum rp_stage { RP_DISPATCH, RP_OPEN, RP_HEADER, RP_SRM, RP_PRIME, RP_AUDIO,
                RP_TASKS, RP_NOTICE, RP_CLOSE, RP_COUNT };
/* Every metric has a single task owner, even during simultaneous transfers.
 * Bins cover zero, 1, 2..3, 4..7 ... us. Keep exact extrema and sums. */
#define RP_METRICS(X) \
    X(canon_prime) X(filename) X(space_query) X(srm) X(ring_prime) X(audio_init) \
    X(capture_spawn) X(encoder_spawn) X(scratch) X(guard) X(dma_first) X(dma_active) \
    X(parameters) X(cache_clean) X(set) X(phase_wait) X(huffman) X(start_to_callback) \
    X(callback_wake) X(no_write_encode) X(overlap_encode) X(space_wait) X(meter) \
    X(rollover) X(headers) X(mirror) X(audio_write) X(osd) X(writer_wake) X(close) \
    X(capture_alone) X(capture_with_writer) X(encoder_wake) X(clip_poll) \
    X(writer_backlog_gap) X(writer_empty_gap)
#define RP_ENUM(name) RP_##name,
enum rp_metric { RP_METRICS(RP_ENUM) RP_METRIC_COUNT };
#undef RP_ENUM
struct rp_metric_data { uint32_t count, peak, bins[33]; uint64_t sum; };
struct rp_sample { unsigned ms, captured, encoded, saved, lost, depth; int temp; };
enum { RP_DISK, RP_CAPTURE_ONLY, RP_ENCODE_ONLY };
static int rp_mode;
static void (*rp_cpu)(unsigned, unsigned *);
static volatile uint32_t rp_callback, rp_cap_signal;

/* Keep failed attempts separately. RPE only describes published frames. */
#define RP_FAIL_LIMIT 32
enum rp_failure_reason {
    RP_NO_ENGINE, RP_NO_PHASE, RP_NOT_READY, RP_EXPIRED, RP_NO_COMPLETION,
    RP_ENGINE_ERROR, RP_NO_SOI, RP_NO_EOI, RP_RASTER, RP_DHT, RP_WHITE
};
struct rp_failure {
    uint32_t frame, attempt, at, duration, reason, drain, phase, kick_age, wait, wakes, error;
};

struct rp_trace {
    struct rp_metric_data metrics[RP_METRIC_COUNT];
    unsigned cpu[8], cpu_start, cpu_us, pool, high, live, padding, skips;
    volatile unsigned released;
    unsigned samples, worker_start, attempts, failed_attempts;
    volatile unsigned write_epoch;
    struct rp_sample trend[121];
    uint32_t stage[RP_COUNT], nc, ne, nw;
    struct rp_capture c[RP_LIMIT];
    struct rp_encode e[RP_LIMIT];
    struct rp_write w[RP_LIMIT];
    struct rp_failure current_failure, failures[RP_FAIL_LIMIT];
    char buffer[4096];
};
static struct rp_trace *rp;
static int rp_menu, rp_on;
static inline unsigned rp_batch_limit(int choice, unsigned maximum)
{
    const unsigned caps[]={0,1,2,4,6};
    if ((unsigned)choice>=sizeof(caps)/sizeof(*caps) || !choice || caps[choice]>maximum)
        return maximum;
    return caps[choice];
}
static uint32_t rp_origin, rp_request_ms;
static void rp_request(int remote)
{
    rp_on = remote || rp_menu;
    if (rp_on)
    {
        rp_origin = get_us_clock();
        rp_request_ms = get_ms_clock();
    }
}
static void rp_end(void)
{
    if (rp) free(rp);
    rp = NULL;
    rp_on = 0;
    rp_mode = RP_DISK;
    rp_cpu = NULL;
}
static int rp_begin(void)
{
    if (!rp_on) return 1;
    lj_wait_ready=0;
    rp = malloc(sizeof(*rp));
    if (!rp) return 0;
    memset(rp,0,sizeof(*rp));
    rp->stage[RP_DISPATCH] = (uint32_t)get_us_clock() - rp_origin;
    return 1;
}
static inline uint32_t rp_now(void)
{
    return rp_on ? (uint32_t)get_us_clock() : 0;
}
static inline void rp_add(enum rp_metric key, uint32_t us)
{
    if (!rp_on) return;
    struct rp_metric_data *h=&rp->metrics[key];
    h->bins[us ? 32-__builtin_clz(us) : 0]++;
    h->count++;
    h->sum+=us;
    if (us>h->peak) h->peak=us;
}
static inline void rp_elapsed(enum rp_metric key, uint32_t start)
{
    if (rp_on) rp_add(key,rp_now()-start);
}
static void rp_sample_now(unsigned ms, unsigned captured, unsigned encoded,
                          unsigned saved, unsigned lost, unsigned depth, int temp)
{
    if (!rp_on || rp->samples>=121) return;
    if (rp->samples && ms-rp->trend[rp->samples-1].ms<10000) return;
    rp->trend[rp->samples++]=(struct rp_sample){ms,captured,encoded,saved,lost,depth,temp};
}
static inline void rp_finish_sample(unsigned ms, unsigned cap, unsigned enc, unsigned saved,
                                    unsigned lost, unsigned depth, int temp)
{
    if (!rp_on) return;
    if (rp->samples && (rp->samples==121 || ms==rp->trend[rp->samples-1].ms)) rp->samples--;
    rp->trend[rp->samples++]=(struct rp_sample){ms,cap,enc,saved,lost,depth,temp};
}
static void rp_mark(enum rp_stage s)
{
    if (rp_on) rp->stage[s] = (uint32_t)get_us_clock() - rp_origin;
}
#define RP_PUSH(stream, ...) do { if (rp_on) { \
    uint32_t index = rp->n##stream++; \
    if (index < RP_LIMIT) rp->stream[index] = (__typeof__(rp->stream[0])){__VA_ARGS__}; \
} } while (0)

/* Versioned rows. Counts include discarded samples so the host can flag truncation. */
static void rp_dump(FILE *log)
{
    if (!rp_on) return;
    char *buf = rp->buffer;
    int used = 0;
    /* Each row is at most 12 decimal words, a label and separators. */
#define RP_LINE(...) do { \
    if (used > (int)sizeof(rp->buffer)-160) { \
        if (FIO_WriteFile(log,buf,used)!=used) return; \
        used=0; \
    } \
    int len=snprintf(buf+used,sizeof(rp->buffer)-used,__VA_ARGS__); \
    if (len<=0 || len>=160) return; \
    used+=len; \
} while (0)
    RP_LINE("RP1 %u %u %u %u %u %u %u %u %u %u %u %u\n",
        rp->nc,rp->ne,rp->nw,rp->stage[0],rp->stage[1],rp->stage[2],rp->stage[3],
        rp->stage[4],rp->stage[5],rp->stage[6],rp->stage[7],rp->stage[8]);
#define RP_NAME(key) #key,
    static const char *const labels[]={RP_METRICS(RP_NAME)};
#undef RP_NAME
    RP_LINE("RPENV %u %u %u %u %u %u %u %u\n",rp_mode,rp->pool,rp->high,
            rp->padding,rp->skips,rp->attempts,rp->failed_attempts,rp->samples);
    if (rp->cpu_us)
        RP_LINE("RPCPU %u %u %u %u %u %u %u %u %u\n",rp->cpu_us,
                rp->cpu[0],rp->cpu[1],rp->cpu[2],rp->cpu[3],
                rp->cpu[4],rp->cpu[5],rp->cpu[6],rp->cpu[7]);
    for (unsigned i=0;i<rp->samples;i++)
    {
        struct rp_sample *v=&rp->trend[i];
        RP_LINE("RPT %u %u %u %u %u %u %d\n",v->ms,v->captured,v->encoded,
                v->saved,v->lost,v->depth,v->temp);
    }
    for (unsigned i=0;i<RP_METRIC_COUNT;i++)
    {
        struct rp_metric_data *h=&rp->metrics[i];
        if (!h->count) continue;
        RP_LINE("RPH %s %u %u %u %u\n",labels[i],h->count,h->peak,
                (unsigned)(h->sum>>32),(unsigned)h->sum);
        for (unsigned j=0;j<33;j++)
            if (h->bins[j]) { RP_LINE("RPB %u %u\n",j,h->bins[j]); }
    }
    for (unsigned i=0; i<rp->nc && i<RP_LIMIT; i++)
    {
        struct rp_capture *c=&rp->c[i];
        RP_LINE("RPC %u %u %u %u %u\n",c->frame,c->at,c->kick,c->check,c->ok);
    }
    for (unsigned i=0; i<rp->ne && i<RP_LIMIT; i++)
    {
        struct rp_encode *e=&rp->e[i];
        RP_LINE("RPE %u %u %u %u %u %u %u %u %u %u %u\n",e->frame,e->at,
            e->alloc,e->total,e->engine,e->ready,e->callback,e->stop,e->bytes,e->depth,e->attempts);
    }
    for (unsigned i=0; i<rp->nw && i<RP_LIMIT; i++)
    {
        struct rp_write *w=&rp->w[i];
        RP_LINE("RPW %u %u %u %u %u %u %u\n",w->frame,w->at,w->duration,
                   w->bytes,w->depth,w->frames,w->ok);
    }
    RP_LINE("RPFAILS %u\n",rp->failed_attempts);
    for (unsigned i=0;i<rp->failed_attempts && i<RP_FAIL_LIMIT;i++)
    {
        const struct rp_failure *f=&rp->failures[i];
        RP_LINE("RPFAIL %u %u %u %u %u %u %u %u %u %u %u\n",
                f->frame,f->attempt,f->at,f->duration,f->reason,f->drain,
                f->phase,f->kick_age,f->wait,f->wakes,f->error);
    }
    if (lj_wait_ready)
    {
        RP_LINE("RPWAIT %u %u %u\n",lj_wait.count,lj_wait.errors,lj_wait.full);
        for (unsigned i=0;i<lj_wait.count;i++)
        {
            const struct lj_wait_row *v=&lj_wait.rows[i];
            RP_LINE("RPWS %u %u %u %u %u\n",v->index,v->age,v->state,v->code,v->object);
        }
    }
    /* All real rows have been formatted. Reuse the arrays to measure a
     * representative trace-only workload (five extra clock reads per frame).
     * No recording tasks run during this calibration. */
    rp->nc=rp->ne=rp->nw=0;
    uint32_t start=get_us_clock();
    for (unsigned i=0;i<256;i++)
    {
        uint32_t a=get_us_clock();
        RP_PUSH(c,i,a-start,0,(uint32_t)get_us_clock()-a,1);
        uint32_t b=get_us_clock();
        uint32_t d=(uint32_t)get_us_clock()-b;
        RP_PUSH(e,i,b-start,d,(uint32_t)get_us_clock()-b,0,0,0,0,0,0,1);
        RP_PUSH(w,i,b-start,0,0,0,1,1);
        __asm__ volatile ("" ::: "memory");
    }
    RP_LINE("RPCAL 256 %u\n",(uint32_t)get_us_clock()-start);
    RP_LINE("RPEND\n");
#undef RP_LINE
    FIO_WriteFile(log,buf,used);
}
#endif
