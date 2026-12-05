/* Read-only camera diagnostic. Writes only its own module result buffer.
 * No engine writes, allocations, graph claims, DMA, or property changes. */
#include "dryos.h"
#include "propvalues.h"
#ifndef BASELINE_READ
#define BASELINE_READ(a) (*(volatile uint32_t *)(uintptr_t)(a))
#endif
#define W(a) BASELINE_READ(a)
const uint32_t rawprobe_abi=1;
static uint32_t rows[30][3];
static unsigned next;
void rawprobe_run(uint32_t out[4])
{
    if (!next) {
        memset(rows,0,sizeof(rows));
        rows[0][1]=RECORDING_STATE;
        rows[0][2]=video_mode_resolution|(video_mode_fps<<8);
        if (W(0xfe234554)==0x3c654 && W(0xfe1129f0)==0x7bdc) {
            rows[0][0]=1;
            if (lv && is_movie_mode() && !RECORDING_STATE &&
                video_mode_resolution==3 && video_mode_fps==25) {
                rows[0][0]=3;
                for (unsigned v=0;v<2;++v) {
                    uint32_t node=0x3ccf0+v*0x70;
                    for (unsigned i=0;i<28;++i)
                        rows[1+v*10+i/3][i%3]=W(node+i*4);
                    const uint32_t offsets[9]={0,0x0c,0x10,0x18,0x1c,0x40,0x44,0x48,0x4c};
                    for (unsigned i=0;i<9;++i)
                        rows[21+v*3+i/3][i%3]=W(0xd2022800+v*0x1000+offsets[i]);
                }
                rows[27][0]=W(0xd2120160); rows[27][1]=W(0xd2120164);
                rows[27][2]=W(0xd2022000);
                rows[28][0]=W(0xd2022078); rows[28][1]=W(0xd20220f8);
                rows[28][2]=get_ms_clock();
            }
        }
        rows[29][0]=RECORDING_STATE;
        rows[29][1]=get_ms_clock();
        rows[29][2]=lv && is_movie_mode();
    }
    out[0]=0x56540000|next;
    memcpy(out+1,rows[next],12);
    next=(next+1)%30;
}
