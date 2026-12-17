#include <assert.h>
#include "../../src/rawbench_cpu.h"
int main(void)
{
    struct rawbench_cpu c = {.ids={1,129,5},.registered=7,.previous=1,.last=0xffff0};
    rawbench_switch(&c,2,1);
    assert(c.previous==1 && c.last==0xffff0);
    c.running=1;
    rawbench_switch(&c,129,0x10);
    rawbench_switch(&c,5,0x12);
    rawbench_switch(&c,0,0x22);
    rawbench_switch(&c,1,0x28);
    assert(c.elapsed[0]==32 && c.elapsed[1]==2 && c.elapsed[2]==16 && c.elapsed[3]==6);
    for (unsigned i=0;i<4;i++) assert(c.switches[i]==1);
    c.registered=1;
    rawbench_switch(&c,5,0x28);
    rawbench_switch(&c,129,0x30);
    assert(c.elapsed[3]==14 && c.elapsed[2]==16);
}
