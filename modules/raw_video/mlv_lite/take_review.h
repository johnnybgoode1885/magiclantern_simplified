#ifndef TAKE_REVIEW_H
#define TAKE_REVIEW_H
#include "meter_packed.h"

/* Last-take review. LJ tiles are sampled before releasing the input
 * slot. Publish only entries whose matching VIDF reached the card. */
enum { RV_W=48, RV_H=27, RV_N=16 };
typedef uint8_t review_tile[RV_H][RV_W];
struct review_strip {
    review_tile tiles[RV_N];
    unsigned frame[RV_N], count;
    unsigned saved[RV_N];
};
static inline uint8_t review_ink(unsigned value, unsigned black)
{
    if (value<=black) return 38;
    if (value>=16300) return 8;
    return 38+41*(value-black)/(16383-black);
}
static inline void review_sample(struct review_strip *s, unsigned f,
                                 const volatile uint16_t *src,const struct meter_raster *v)
{
    if (!s || f%5 || !src || !meter_geometry(v) || v->bits!=14) return;
    unsigned i=f/5%RV_N;
    s->frame[i]=f;
    s->saved[i]=0;
    for (unsigned y=0;y<RV_H;y++)
    {
        unsigned line=v->y+(((2*y+1)*v->height/(2*RV_H))&~1u);
        const volatile uint16_t *p=src+line*(v->pitch/2);
        for (unsigned x=0;x<RV_W;x++)
        {
            unsigned g=v->x/8+(2*x+1)*(v->width/8)/(2*RV_W);
            s->tiles[i][y][x]=review_ink(meter_pair(p+7*g,14)&16383,2048)      /* green comes first */;
        }
    }
    s->count=f/5+1;
}
static inline void review_written(struct review_strip *s,unsigned f)
{
    unsigned i=f/5%RV_N;
    if (s && !(f%5) && s->frame[i]==f) s->saved[i]=f+1;
}
static inline int review_find(const struct review_strip *s,unsigned n)
{
    if (!s) return -1;
    for (unsigned j=s->count>RV_N?s->count-RV_N:0;j<s->count;j++)
        if (s->saved[j%RV_N]==s->frame[j%RV_N]+1 && !n--) return j%RV_N;
    return -1;
}

/* A growing FIFO has a different deadline from a full card. Require
 * two consecutive positive observations before displaying a forecast. */
struct queue_trend { unsigned tick, depth, rising, seconds; };
static inline void queue_observe(struct queue_trend *s,unsigned now,unsigned depth,unsigned capacity)
{
    unsigned dt=now-s->tick;
    if (dt<1000) return;
    if (dt>4000 || depth<=s->depth || !capacity) s->rising=s->seconds=0;
    else if (++s->rising>=2)
    {
        unsigned room=capacity>depth ? capacity-depth : 0;
        s->seconds=1+room*dt/((depth-s->depth)*1000);
    }
    s->tick=now;
    s->depth=depth;
}
#endif
