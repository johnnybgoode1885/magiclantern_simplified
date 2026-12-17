#ifndef MF_RAMP_H
#define MF_RAMP_H
#include "match.h"
/* A three-point exposure curve in thirds of a stop. Use integer progress
 * so even and odd shot counts both hit the endpoints exactly. */
static inline int ramp_ev8(int start,int mid,int end,unsigned pos,unsigned total)
{
    if (total<2 || total>1000000 || pos>=total) return 0;
    int span=total-1, x=2*pos;
    if (x>span) { start=mid; mid=end; x-=span; }
    int v=(start*(span-x)+mid*x)*8;
    return (v+(v<0?-1:1)*3*span/2)/(3*span);
}
#endif
