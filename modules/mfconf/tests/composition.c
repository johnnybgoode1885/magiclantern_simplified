#include "../dof_plan.h"
#include "../framing.h"

#define VERIFY(x) do { if (!(x)) return __LINE__; } while (0)
static int composition_test(void)
{
    static uint8_t canvas[480*960];
    struct frame_ticks t = {0};
    VERIFY(!frame_mode(7,0) && !frame_mode(1,2) && !frame_mode(-1,3));
    for (int res = 0; res <= 3; res += 3)
    for (int i = 1; i <= 6; i++)
    {
        unsigned mode = frame_mode(i,res);
        VERIFY(frame_paint(&t,canvas,960,mode,5));
        VERIFY(!frame_paint(&t,canvas,960,mode,5));
        unsigned count = 0, x0 = 720, y0 = 480, x1 = 0, y1 = 0;
        for (unsigned k = 0; k < sizeof canvas; k++) if (canvas[k])
        {
            unsigned x = k%960, y = k/960;
            VERIFY(x < 720 && y >= (res ? 50 : 37) && y < (res ? 430 : 442));
            if (x < x0) x0 = x;
            if (y < y0) y0 = y;
            if (x > x1) x1 = x;
            if (y > y1) y1 = y;
            count++;
        }
        VERIFY(count == 124 && x0+x1 >= 718 && x0+x1 <= 719 && y0+y1 >= 478 && y0+y1 <= 479);
        if (i == 1) VERIFY(x0 == 0 && y0 == 89);
        if (i == 6) VERIFY(x1-x0+1 == (res ? 214 : 228));
    }
    VERIFY(frame_paint(&t,canvas,960,0,5));
    canvas[89*960] = 5;
    VERIFY(frame_paint(&t,canvas,960,1,5));
    canvas[89*960+1] = 7;
    VERIFY(frame_paint(&t,canvas,960,0,5));
    VERIFY(canvas[89*960] == 5 && canvas[89*960+1] == 7);
    struct dof_range r = dof_range_at(50,80,30,200);
    VERIFY(r.hyper == 10516 && r.near_mm == 1706 && r.far_mm == 2423);
    VERIFY(!dof_range_at(50,80,30,0).near_mm && !dof_range_at(50,0,30,200).hyper);
    VERIFY(!dof_range_at(100,80,20,20).near_mm);
    VERIFY(dof_range_at(50,80,30,65535).near_mm == r.hyper);
    VERIFY(dof_range_at(50,80,30,1052).far_mm == ~0u);
    VERIFY(!dof_next(100,28,10,40,100));
    unsigned cm = 200;
    for (int i = 0; i < 32 && cm < 65535; i++)
    {
        unsigned next = dof_next(50,80,30,cm,65535);
        VERIFY(next > cm && next <= 65535);
        VERIFY(dof_range_at(50,80,30,next).near_mm <= dof_range_at(50,80,30,cm).far_mm);
        cm = next;
    }
    VERIFY(cm == 65535);
    return 0;
}
#ifndef EMBEDDED_TEST
#include <stdio.h>
int main(void)
{
    int result = composition_test();
    if (result) printf("Failed line %d\n",result);
    else puts("PASS 12 framing layouts, ownership, lens limits, stack progression");
    return result;
}
#endif
