#ifndef ML_PCM_MONITOR_H
#define ML_PCM_MONITOR_H
#include <stdint.h>

/* 70D audio-common.c peak history and dB thresholds adapted to the
 * writer's 48 kHz s16 stream. Never retain a pointer to the ring. */
struct pcm_monitor {
    unsigned enabled, ahead, samples, skipped, rails, peak, quiet, longest;
    unsigned block, count, recent[6], latest, last_ms, drops;
};

static inline int pcm_db(unsigned peak)
{
    /* ceil(32768 * 10^(-(dB+0.5)/20)), nearest dB at -60 dBFS */
    static const uint16_t level[] = {
        30935, 27571, 24573, 21901, 19519, 17397, 15505, 13819, 12316, 10977,
        9783, 8719, 7771, 6926, 6173, 5502, 4903, 4370, 3895, 3471,
        3094, 2758, 2458, 2191, 1952, 1740, 1551, 1382, 1232, 1098,
        979, 872, 778, 693, 618, 551, 491, 437, 390, 348,
        310, 276, 246, 220, 196, 174, 156, 139, 124, 110,
        98, 88, 78, 70, 62, 56, 50, 44, 39, 35
    };
    for (int i=0;i<60;i++) if (peak>=level[i]) return -i;
    return -60;
}

static inline unsigned pcm_hold(const struct pcm_monitor *m)
{
    unsigned peak=m->block;
    for (int i=0;i<6;i++) if (peak<m->recent[i]) peak=m->recent[i];
    return peak;
}

static inline void pcm_window(struct pcm_monitor *m)
{
    if (m->block>m->peak) m->peak=m->block;
    for (int i=5;i>0;i--) m->recent[i]=m->recent[i-1];
    m->recent[0]=m->latest=m->block;
    m->count=m->block=0;
}

static inline void pcm_lane(struct pcm_monitor *m, const volatile int16_t *p,
                               unsigned n,unsigned stride)
{
    unsigned peak=m->block, quiet=m->quiet, longest=m->longest, rails=m->rails;
    m->samples+=n;
    for (unsigned i=0;i<n;i++)
    {
        int sample=p[i*stride];
        unsigned mag=sample<0 ? -sample : sample;
        if (mag>peak) peak=mag;
        if (sample==32767 || sample==-32768) rails++;
        quiet=mag<=32 ? quiet+1 : 0;
        if (quiet>longest) longest=quiet;
        if (++m->count==24000)
        {
            m->block=peak;
            pcm_window(m);
            peak=0;
        }
    }
    m->block=peak;
    m->quiet=quiet;
    m->longest=longest;
    m->rails=rails;
    if (peak>m->peak) m->peak=peak;
}

static inline void pcm_samples(struct pcm_monitor *m,const volatile int16_t *p,unsigned n)
{
    pcm_lane(m,p,n,1);
}

/* ahead counts bytes already scanned but still queued. Scan at most
 * half a second per writer pass. Never advance the writer or delay a
 * scheduled flush to complete a measurement. */
static inline unsigned pcm_poll_input(struct pcm_monitor *m,struct pcm_monitor *r, const volatile int16_t *ring,
    unsigned cap, unsigned pos, unsigned avail, unsigned budget, uint32_t now)
{
    unsigned step=r ? 4 : 2;
    if (!m->enabled || !ring || !cap || (cap|pos)&(step-1) || avail>cap || avail<=m->ahead)
        return 0;
    unsigned n=(avail-m->ahead)&~(step-1);
    if (n>budget) n=budget&~(step-1);
    if (!n) return 0;
    unsigned off=(pos%cap+m->ahead)%cap;
    unsigned first=n<cap-off ? n : cap-off;
    for (unsigned i=0;i<step/2;i++)
    {
        struct pcm_monitor *lane=i ? r : m;
        pcm_lane(lane,ring+off/2+i,first/step,step/2);
        if (first<n) pcm_lane(lane,ring+i,(n-first)/step,step/2);
    }
    m->ahead+=n;
    m->last_ms=now;
    return n;
}

static inline unsigned pcm_poll(struct pcm_monitor *m,const volatile int16_t *ring,
    unsigned cap,unsigned pos,unsigned avail,unsigned budget,uint32_t now)
{
    return pcm_poll_input(m,0,ring,cap,pos,avail,budget,now);
}

static inline void pcm_release_input(struct pcm_monitor *m,struct pcm_monitor *r,unsigned bytes)
{
    if (m->ahead>=bytes) m->ahead-=bytes;
    else
    {
        m->skipped+=(bytes-m->ahead)/(r ? 4 : 2);
        if (r)
        {
            r->quiet=r->count=r->block=r->latest=0;
            for (int i=0;i<6;i++) r->recent[i]=0;
        }
        m->ahead=m->quiet=m->count=m->block=m->latest=0;
        for (int i=0;i<6;i++) m->recent[i]=0;
    }
}
static inline void pcm_release(struct pcm_monitor *m,unsigned bytes)
{
    pcm_release_input(m,0,bytes);
}
#endif
