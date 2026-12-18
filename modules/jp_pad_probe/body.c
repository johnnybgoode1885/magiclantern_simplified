/* Standalone parked-frame diagnostic. Recorder builds share the same engine. */
#define PAIR_COUNT 6
#define SELECT_INPUT(i) ((void)(i))
#define UPPER_DATA 0x46234710u
#include "engine.h"
const uint32_t rawprobe_abi=1;
static unsigned page;
void rawprobe_run(uint32_t out[4]){
    if(page>=107){out[0]=out[1]=out[2]=out[3]=0;return;}
    if(!page)run();
    if(page==49)cleanup();
    out[0]=page+1;
    for(unsigned i=0;i<3;i++)out[i+1]=words[page][i];
    page++;
}
