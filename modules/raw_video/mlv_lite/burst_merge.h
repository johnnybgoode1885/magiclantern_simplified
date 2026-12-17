#ifndef BURST_MERGE_5D4_H
#define BURST_MERGE_5D4_H
#include <stdint.h>
/* Fixed exposure, matched black and white levels, 2..8 unpacked frames.
 * Preserve Bayer phase. x,y offsets map reference pixels to input pixels. */
struct burst_frame { const uint16_t *p; int x,y; };
static inline unsigned burst_diff(unsigned a,unsigned b) { return a>b?a-b:b-a; }
static inline int burst_align(const uint16_t *ref,struct burst_frame *other,int w,int h)
{
    if (!ref || !other || !other->p || w<64 || h<64 || w>8192 || h>8192) return 0;
    unsigned best=UINT32_MAX,second=UINT32_MAX;
    int bx=0,by=0;
    for(int dy=-8;dy<=8;dy+=2)
        for(int dx=-8;dx<=8;dx+=2)
        {
            unsigned error=0;
            for(int y=8;y<h-8;y+=12)
                for(int x=9;x<w-8;x+=14)
                {
                    unsigned d=burst_diff(ref[y*w+x],other->p[(y+dy)*w+x+dx]);
                    error+=d>1024?1024:d;
                }
            if (error<best) {second=best;best=error;bx=dx;by=dy;}
            else if (error<second) second=error;
        }
    /* Reject flat, repetitive or weakly registered frames. */
    if (second<=best+best/16) return 0;
    other->x=bx; other->y=by;
    return 1;
}
/* One weight per Bayer quad protects color when a subject moves or
 * only one channel clips. Never borrow a missing border from another row. */
static inline int burst_merge(const struct burst_frame *frames,unsigned count,int w,int h,
                              unsigned white,unsigned tolerance,uint16_t *out)
{
    if (!frames || !out || count<2 || count>8 || w<2 || h<2 || (w&1) ||
        w>8192 || h>8192 || !white || white>16383 || !tolerance || tolerance>4096 ||
        frames[0].x || frames[0].y) return 0;
    for(unsigned i=0;i<count;i++)
        if (!frames[i].p || (frames[i].x&1) || (frames[i].y&1) ||
            frames[i].x< -8 || frames[i].x>8 || frames[i].y< -8 || frames[i].y>8) return 0;
    int offsets[4]={0,1,w,w+1};
    for(int y=0;y+1<h;y+=2) for(int x=0;x<w;x+=2)
    {
        int origin=y*w+x;
        const uint16_t *ref=frames[0].p+origin;
        unsigned total=tolerance,sums[4];
        for(int k=0;k<4;k++) sums[k]=ref[offsets[k]]*total;
        for(unsigned i=1;i<count;i++)
        {
            int xx=x+frames[i].x,yy=y+frames[i].y;
            if (xx<0 || yy<0 || xx+1>=w || yy+1>=h) continue;
            const uint16_t *p=frames[i].p+yy*w+xx;
            unsigned peak=0;
            for(int k=0;k<4;k++)
            {
                unsigned a=ref[offsets[k]],b=p[offsets[k]];
                if (a>=white || b>=white) { peak=tolerance; break; }
                unsigned d=burst_diff(a,b);
                if (d>peak) peak=d;
            }
            if (peak>=tolerance) continue;
            unsigned weight=tolerance-peak;
            total+=weight;
            for(int k=0;k<4;k++) sums[k]+=p[offsets[k]]*weight;
        }
        for(int k=0;k<4;k++) out[origin+offsets[k]]=(sums[k]+total/2)/total;
    }
    if (h&1) for(int x=0;x<w;x++) out[(h-1)*w+x]=frames[0].p[(h-1)*w+x];
    return 1;
}
#endif
