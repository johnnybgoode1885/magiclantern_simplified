#include <stdint.h>
const uint32_t rawprobe_abi=1;
static unsigned page;
#ifndef READ
#define READ(x) (*(const volatile uint32_t *)(uintptr_t)(x))
#endif
void rawprobe_run(uint32_t out[4]){
    if(page>=32){out[0]=out[1]=out[2]=out[3]=0;return;}
    unsigned addr=(page<16?0x10578:0x41ac4078)+12*(page%16);
    out[0]=addr;
    for(unsigned i=0;i<3;i++)out[i+1]=READ(addr+4*i);
    page++;
}
