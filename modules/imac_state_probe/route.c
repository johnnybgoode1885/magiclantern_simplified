/* Read-only fixed RAM/ROM snapshot. No engine MMIO, API setup, DMA,
 * allocations, graph claims or persistent properties. */
#include "dryos.h"
#include "propvalues.h"
#ifndef IMAC_READ
#define IMAC_READ(a) (*(volatile uint32_t *)(uintptr_t)(a))
#endif
#define W(a) IMAC_READ(a)
const uint32_t rawprobe_abi=1;
static uint32_t rows[28][3];
static unsigned next;
void rawprobe_run(uint32_t out[4])
{
 if(!next) {
  memset(rows,0,sizeof(rows));
  rows[0][1]=RECORDING_STATE;
  rows[0][2]=video_mode_resolution|(video_mode_fps<<8);
  if(W(0xfe234554)==0x3c654 && W(0xfe1129f0)==0x7bdc) {
   rows[0][0]=1;
   if(lv && is_movie_mode() && RECORDING_STATE==2 && video_mode_resolution==3 && video_mode_fps==25) {
    rows[0][0]=3;
    for(unsigned v=0;v<2;++v)
     for(unsigned i=0;i<37;++i)
      rows[1+13*v+i/3][i%3]=W(0x3c850+148*v+4*i);
   }
  }
  rows[27][0]=RECORDING_STATE;rows[27][1]=get_ms_clock();
  rows[27][2]=lv && is_movie_mode();
 }
 out[0]=0x494d0000|next;memcpy(out+1,rows[next],12);next=(next+1)%28;
}
