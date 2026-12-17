#include "../shot_math.h"
#include "../dof_plan.h"
#define PLAN_TEST(c) do { if (!(c)) return __LINE__; } while (0)
static int shot_test(void)
{
    PLAN_TEST(nd_duration_us(112,125,20)==8192000);
    PLAN_TEST(nd_duration_us(160,8000,0)==125);
    PLAN_TEST(nd_duration_us(16,320,32)==2097152000000ULL);
    PLAN_TEST(nd_duration_us(56,10,1)==1414210);
    PLAN_TEST(!nd_duration_us(0,125,20) && !nd_duration_us(56,10,33));
    struct interval_plan p=interval_plan_for(5,1800,25);
    PLAN_TEST(p.frames==360 && p.span==1795 && p.playback10==144);
    PLAN_TEST(interval_plan_for(7,60,24).frames==9);
    PLAN_TEST(interval_plan_for(3600,60,60).frames==1);
    PLAN_TEST(!interval_plan_for(0,60,24).frames);
    PLAN_TEST(interval_plan_for(1,86400,60).frames==86400);
    PLAN_TEST(airy_tenths(80)==108 && defocus_um(30,80)==27);
    PLAN_TEST(!defocus_um(10,80) && !defocus_um(30,320));
    PLAN_TEST(dof_next(50,80,27,200,65535)<dof_next(50,80,30,200,65535));
    for (unsigned coc=10;coc<=30;coc+=10)
    {
        unsigned prev=coc;
        for (unsigned n=7;n<=990;n++)
        {
            unsigned curr=defocus_um(coc,n);
            PLAN_TEST(curr<=prev);
            prev=curr;
        }
    }
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void) {return shot_test();}
#endif
