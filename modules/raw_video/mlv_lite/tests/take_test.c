#include "../take_tools.h"
#define TAKE_CHECK(x) do { if (!(x)) return __LINE__; } while (0)
static int take_test(void)
{
    uint32_t start=0xfffffff0;
    static const uint32_t secs[]={0,5,10,15,30,60,120,300,600};
    for (unsigned i=1; i<=8; i++)
    {
        struct take_policy p=take_begin(1,i,0,start);
        uint32_t end=start+secs[i]*1000;
        TAKE_CHECK(take_left(&p,start)==secs[i] && take_left(&p,end-1)==1);
        TAKE_CHECK(!take_stop(&p,end-1,100) && take_stop(&p,end,0));
        TAKE_CHECK(p.reason==TAKE_TIMER && !take_left(&p,end));
        p=take_begin(0,i,1,start);
        TAKE_CHECK(!take_stop(&p,end,100) && !p.ms && !p.threshold);
    }
    for (unsigned i=1; i<=3; i++)
    {
        struct take_policy p=take_begin(1,1,i,start);
        unsigned n=i==1 ? 1 : i==2 ? 3 : 10;
        TAKE_CHECK(!take_stop(&p,start,n-1));
        TAKE_CHECK(take_stop(&p,start,n) && p.reason==TAKE_LOSS);
        TAKE_CHECK(take_stop(&p,start+6000,0) && p.reason==TAKE_LOSS);
    }
    struct take_policy p=take_begin(1,0,0,start);
    TAKE_CHECK(!take_stop(&p,start+600000,999));
    TAKE_CHECK(take_kbps(102000000,2000000,1000000)==100000);
    TAKE_CHECK(take_kbps(100000000,0,1000000)==100000);
    TAKE_CHECK(!take_kbps(123,0,0) && !take_kbps(1,2,3));
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void){return take_test();}
#endif
