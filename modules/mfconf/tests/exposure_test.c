#include "../exposure_plans.h"

static int exposure_test(const uint16_t *labels)
{
    struct angle_plan plan=angle_for(25000,1800,50,labels);
    if (plan.den!=50 || plan.angle10!=1800 || plan.tv!=101) return 81;
    plan=angle_for(24000,1728,0,labels);
    if (plan.den!=50 || plan.angle10!=1728) return 82;
    plan=angle_for(29970,1800,60,labels);
    if (plan.den!=60 || plan.angle10!=1798) return 83;
    if (angle_for(0,1800,0,labels).tv || angle_for(119880,1800,60,labels).tv ||
        angle_for(25000,1800,55,labels).tv) return 84;
    if (nd_for_time(136,1000,1)!=20 || nd_for_time(56,10,1)!=0 ||
        nd_for_time(16,320,1)!=-1 || nd_for_time(160,8000,100)!=-1) return 85;
    for (unsigned i=0;i<=54;i++) if (dial_index(dial_tv(i))!=(int)i) return 86;
    if (range_for(100,101,3).count || range_for(101,101,3).count) return 87;
    for (unsigned dir=0;dir<2;dir++)
    {
        struct range_plan p=range_for(dir?101:112,dir?112:101,3);
        if (p.count!=3 || range_tv(p,0)!=(dir?101:112) ||
            range_tv(p,1)!=(dir?109:104) || range_tv(p,2)!=(dir?112:101) ||
            range_tv(p,3)) return 88;
    }
    return 0;
}
#ifndef EMBEDDED_TEST
#include "labels.inc"
int main(void){return exposure_test(values_shutter);}
#endif
