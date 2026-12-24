#pragma once
#include "luts.h"
/* Minolta and Konica have a hand-made LUT each (luts.h). Trichrome is computed
 * from real filter and film data, also in luts.h. The Technicolor prints are
 * display RGB mixes in thousandths, by eye: the dye print and the early red
 * and cyan print. Contrast is in percent around middle gray. */
static const struct process_mix { const char *name; int16_t mix[9]; int contrast; const unsigned char (*rgb)[3]; } processes[] = {
    {"Trichrome",           {0}, 0, trichrome_rgb},
    {"Technicolor 3-strip", {1420,-330,-70, -190,1340,-150, -80,-270,1310}, 20, 0},
    {"Technicolor 2-strip", {1050, -50,  0,  120, 690, 190, 120, 660, 200}, 10, 0},
};
enum { LUTS=sizeof(film_luts)/sizeof(*film_luts), PROCESSES=sizeof(processes)/sizeof(*processes) };

static const char *mix_name(unsigned index) {
    return index<LUTS?film_luts[index].name:processes[index-LUTS].name;
}
static void mix_table(unsigned index, unsigned char out[729][3])
{
    if(index<LUTS) {memcpy(out,film_luts[index].rgb,sizeof(film_luts[index].rgb));return;}
    const struct process_mix *p=&processes[index-LUTS];
    if(p->rgb) {memcpy(out,p->rgb,729*3);return;}
    for(int i=0;i<729;i++) {
        int r=i%9, g=i/9%9, b=i/81;
        for(int j=0;j<3;j++) {
            int v=r*p->mix[3*j]+g*p->mix[3*j+1]+b*p->mix[3*j+2];
            v=4000+(v-4000)*(100+p->contrast)/100;
            out[i][j]=clamp8((v*255+4000)/8000);
        }
    }
}
