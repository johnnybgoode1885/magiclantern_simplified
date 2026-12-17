#ifndef MF_SCENE_WATCH_H
#define MF_SCENE_WATCH_H
#include <stdint.h>

/* Asintes get_spot_motion and exposure/steady triggers. Keep two tiny
 * luma grids, never a pointer to an Imac frame. */
enum { SCENE_W=36, SCENE_H=24, SCENE_N=SCENE_W*SCENE_H };
struct scene_grid { uint8_t y[SCENE_N]; };
struct scene_watch {
    struct scene_grid previous;
    unsigned height,zone,threshold,valid,events,worst,light_peak;
    unsigned motion[9],peak,hot,active,steady_ms,longest;
    int change;
    uint32_t tick;
};

static inline int scene_read(struct scene_grid *g,const volatile uint8_t *src,
                             int w,int h,int pitch)
{
    if (!src || w!=900 || (h!=475 && h!=506) || pitch!=1856) return 0;
    for (int y=0;y<SCENE_H;y++)
    {
        unsigned row=(2*y+1)*h/(2*SCENE_H);
        for (int x=0;x<SCENE_W;x++)
            g->y[y*SCENE_W+x]=src[row*pitch+2*(25*x+12)+1];
    }
    return 1;
}

/* Zone 0 monitors the whole preview. Zones 1..9 run in reading order.
 * Suppress a common luma shift in the difference map. Steadiness still
 * requires both low residual motion and low brightness change. */
static inline int scene_note(struct scene_watch *s,const struct scene_grid *g,
                             unsigned h,unsigned zone,unsigned threshold,uint32_t now)
{
    if ((h!=506 && h!=475) || zone>9 || !threshold || threshold>255) { s->height=0; return 0; }
    unsigned dt=now-s->tick;
    if (s->height!=h || s->threshold!=threshold || s->zone!=zone || dt>350)
    {
        s->previous=*g;
        s->height=h; s->tick=now; s->zone=zone; s->threshold=threshold;
        s->valid=s->active=s->steady_ms=0;
        return 0;
    }
    if (!dt) return 0;
    int shifts[9]={0},changed=0;
    for (unsigned i=0;i<SCENE_N;i++)
    {
        int d=(int)g->y[i]-s->previous.y[i];
        shifts[(i/(SCENE_W*8))*3+(i%SCENE_W)/12]+=d;
        changed|=d!=0;
    }
    /* A repeated/frozen buffer cannot establish stability. */
    if (!changed) return 0;
    /* The median regional shift keeps an isolated moving highlight
     * from introducing a false offset in the eight stationary regions. */
    for (int i=1;i<9;i++)
    {
        int j=i, value=shifts[i];
        while (j && shifts[j-1]>value) { shifts[j]=shifts[j-1]; j--; }
        shifts[j]=value;
    }
    s->change=(shifts[4]+(shifts[4]<0?-48:48))/96;
    unsigned light=s->change<0?-s->change:s->change;
    unsigned residual[9]={0};
    for (unsigned i=0;i<SCENE_N;i++)
    {
        int d=(int)g->y[i]-s->previous.y[i]-s->change;
        residual[(i/(SCENE_W*8))*3+(i%SCENE_W)/12]+=d<0?-d:d;
    }
    s->peak=s->hot=0;
    for (unsigned j=0;j<9;j++)
    {
        unsigned score=(residual[j]+48)/96;
        s->motion[j]=score;
        if ((!zone || zone==j+1) && score>s->peak) { s->peak=score; s->hot=j+1; }
    }
    if (s->peak>s->worst) s->worst=s->peak;
    if (light>s->light_peak) s->light_peak=light;
    unsigned active=(s->peak>=threshold ? 1u:0u) | (light>=threshold ? 2u:0u);
    if (active && !s->active) s->events++;
    s->steady_ms=active ? 0 : s->steady_ms+dt;
    if (s->steady_ms>s->longest) s->longest=s->steady_ms;
    s->active=active;
    s->valid=1;
    s->previous=*g;
    s->tick=now;
    return 1;
}
#endif
