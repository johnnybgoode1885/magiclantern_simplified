#ifndef MF_EXPOSURE_PLANS_H
#define MF_EXPOSURE_PLANS_H
#include <stdint.h>
#include "match.h"
#include "shot_math.h"

/* Canon third-stop dial coordinates. The two intermediate Tv codes
 * have unequal widths in eighth-stop units. */
static inline unsigned dial_tv(unsigned index)
{
    static const unsigned offset[]={0,3,5};
    return index<=54 ? 16+8*(index/3)+offset[index%3] : 0;
}

static inline int dial_index(unsigned tv)
{
    if (tv<16 || tv>160) return -1;
    unsigned i=(tv-16)/8*3+(tv%8==3 ? 1 : tv%8==5 ? 2 : 0);
    return dial_tv(i)==tv ? (int)i : -1;
}

struct angle_plan { unsigned tv,den,angle10; };

/* R6 movtweaks angles. Compare shutter labels, never program timers.
 * Optional 50/60 Hz filter assumes two brightness cycles per AC cycle. */
static inline struct angle_plan angle_for(unsigned fps1000,unsigned target,
                                         unsigned hz,const uint16_t *labels)
{
    struct angle_plan best={0};
    if (!labels || fps1000<1000 || fps1000>120000 || target<450 || target>3600 ||
        (hz && hz!=50 && hz!=60)) return best;
    unsigned error=~0u;
    for (unsigned i=27;i<=54;i++)
    {
        unsigned tv=dial_tv(i), den=labels[tv-15];
        if (!den || den*1000<fps1000 || (hz && (2*hz)%den)) continue;
        unsigned angle=(3600*fps1000+den*500)/(den*1000);
        unsigned delta=angle>target ? angle-target : target-angle;
        if (delta<error)
        {
            best=(struct angle_plan){tv,den,angle};
            error=delta;
        }
    }
    return best;
}

struct range_plan { int first,last,step; unsigned count; };

/* Asintes HDR shutter series with explicit endpoints, in either order.
 * Include the last exposure even when the final step is smaller. */
static inline struct range_plan range_for(unsigned a,unsigned b,unsigned step)
{
    int start=dial_index(a),end=dial_index(b);
    if (start<0 || end<0 || start==end || !step || step>9)
        return (struct range_plan){0};
    unsigned span=start<end ? end-start : start-end;
    return (struct range_plan){start,end,start<end?(int)step:-(int)step,
                               1+(span+step-1)/step};
}

static inline unsigned range_tv(struct range_plan p,unsigned index)
{
    if (index>=p.count) return 0;
    return dial_tv(index==p.count-1 ? p.last : p.first+p.step*(int)index);
}

/* Inverse of the 70D bulb_nd exposure estimate. Pick the half stop
 * nearest in log exposure using the fourth root of two as boundary. */
static inline int nd_for_time(unsigned tv,unsigned label,unsigned seconds)
{
    uint64_t target=1000000ULL*seconds;
    if (!seconds || seconds>3600) return -1;
    for (int half=0;half<=32;half++)
    {
        uint64_t us=nd_duration_us(tv,label,half);
        if (!us || (!half && us>target)) return -1;
        if (target*100000<=us*118921) return half;
    }
    return -1;
}
#endif
