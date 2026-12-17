#ifndef LJ_PRECAPTURE_H
#define LJ_PRECAPTURE_H
#include "meter_packed.h"
#include "fhd_lj_store.h"

/* FHD25. Keep the audio case inside the three-second age guard. */
static inline unsigned pre_limit(unsigned choice,int audio)
{
    return choice==4 ? (audio ? 64 : 96) : choice==3 ? 32 : choice==2 ? 16 : 8;
}

/* The encoder has reported pressure. Simulate retiring the shortest
 * prefix that frees one contiguous maximum reservation. Only the writer
 * moves tail. The encoder still verifies the reservation independently. */
static inline unsigned pre_make_room(const struct lj_record *q,unsigned mask,
    unsigned tail,unsigned depth,unsigned drop,struct lj_place cursor,
    const uint32_t *start,const uint32_t *end,unsigned areas,
    unsigned header,unsigned alignment,unsigned maximum)
{
    if (!depth || drop>=depth || cursor.area>=areas ||
        cursor.pos!=q[(tail+depth-1)&mask].end) return drop;
    while (drop<depth)
    {
        uint32_t oldest=q[(tail+drop)&mask].hdr;
        if (!oldest || lj_room(&cursor,start,end,areas,oldest,header,alignment,maximum)) break;
        drop++;
    }
    return drop;
}

/* Only the writer retires published JPEGs. A blocked allocation can
 * require freeing a whole lease suffix even below the frame limit. */
static inline unsigned pre_release(unsigned queued, unsigned limit, int pressure)
{
    if (queued>limit) return queued-limit;
    return pressure && queued ? 1 : 0;
}

/* PCM counters are absolute since audio start. Keep four seconds while
 * waiting for a trigger. Offset trimming must not skip these bytes twice. */
static inline uint32_t pre_audio_tail(uint32_t pos, uint32_t rate)
{
    return pos>4*rate ? (pos-4*rate)&~3u : 0;
}

struct pre_watch {
    uint16_t prior[192];
    uint32_t last;
    unsigned count,peak,soft,hits;
};

/* Asintes bolt_rec absolute and relative thresholds, using the saved
 * crop. The input remains owned until the encoder advances encoded_next. */
static inline int pre_event(struct pre_watch *w,const volatile uint16_t *src,
                            const struct meter_raster *v,unsigned tick,unsigned mode)
{
    if (!src || !v || v->bits!=14 || !meter_geometry(v) || mode<1 || mode>3) return 0;
    if (w->count && w->last==tick) return 0;
    if (w->count && tick-w->last>200000) w->count=w->hits=w->peak=w->soft=0;
    w->last=tick;
    int diff[192],sum=0;
    unsigned light=0,edge=0,flash=0;
    unsigned groups=v->width/8;
    for (unsigned i=0;i<192;i++)
    {
        unsigned x=i%16,y=i/16;
        unsigned g=mode==2 ? groups/2-8+x : (2*x+1)*(groups-1)/32;
        unsigned row=mode==2 ? v->height/2-48+8*y : (2*y+1)*v->height/24;
        const volatile uint16_t *p=src+(v->y+(row&~1u))*(v->pitch/2)+(v->x/8+g)*7;
        unsigned value=meter_pair(p,14)>>16;
        diff[i]=(int)value-w->prior[i];
        if (value>=10000 && diff[i]>=1000) flash++;
        w->prior[i]=value;
        sum+=diff[i];
        if (mode==2)
        {
            unsigned next=meter_pair(p+7,14)>>16;
            edge+=value>next ? value-next : next-value;
            light+=value>2048 ? value-2048 : 0;
        }
    }
    w->count++;
    if (mode==3) return w->count>2 && flash>=3;
    if (mode==1)
    {
        unsigned motion=0;
        for (int i=0;i<192;i++)
        {
            int d=diff[i]-sum/192;
            motion+=d<0 ? -d : d;
        }
        w->hits=w->count>5 && motion>=192*320 ? w->hits+1 : 0;
    }
    else
    {
        unsigned score=edge*128/(light+192*512);
        if (score>w->peak) w->peak=score;
        if (w->count>4 && w->peak>=8 && score*4<w->peak*3) w->soft=1;
        w->hits=w->soft && score*10>=w->peak*9 ? w->hits+1 : 0;
    }
    return w->hits>=2;
}
#endif
