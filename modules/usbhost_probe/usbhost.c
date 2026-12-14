#include "sample.h"
const uint32_t rawprobe_abi=1;
static uint32_t snapshot[12];
static unsigned row;

void rawprobe_run(uint32_t result[4])
{
    if (row>=4 || !matches_rom())
    {
        result[0]=0x5548ffff;
        result[1]=result[2]=result[3]=0;
        return;
    }
    if (!row) host_sample(snapshot);
    result[0]=0x55480000+row;
    for (unsigned j=0;j<3;j++) result[1+j]=snapshot[row*3+j];
    row++;
}
