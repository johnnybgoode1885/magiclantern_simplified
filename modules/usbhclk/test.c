#include <assert.h>
#include <stdint.h>
#include <stdio.h>
static unsigned lv,plug,step;
static const uint32_t addr[]={0xd209b5d0,0xd6005004,0xd209b5d0,0xd6005004,0xd6005000,0xd600500c,0xd6003010,0xd6003014,0xd6005004,0xd209b5d0};
static uint32_t get(uint32_t a){
    if(a==0xfe3e02dc)return 0xd2032802;
    if(a==0xfe4cbbe8)return 0x4604b510;
    if(a==0x9870||a==0x9878||a==0xf990)return plug;
    assert(step>=2 && step<8 && addr[step]==a);
    return step++;
}
static void put(uint32_t a,uint32_t v){
    assert(step<10 && (step<2||step>=8) && addr[step]==a);
    assert(v==(step==0?0x03000010:step==1?7:0));
    step++;
}
#define GET get
#define PUT put
#include "clock_test.h"
int main(void){
    lv=1;sample();lv=0;plug=1;sample();plug=0;assert(!step);
    sample();sample();assert(step==10 && result.count==2);
    for(unsigned i=0;i<6;i++)assert(result.v[i]==i+2);
    puts("PASS v6 idle gates, six reads, clock writes only, ordered cleanup, one shot");
}
