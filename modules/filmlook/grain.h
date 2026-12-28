#pragma once
#include "expired.h"
/* Film grain. Makers publish it as rms granularity: the density noise seen through a 48 um
 * hole, times 1000. Kodak's negative films only have a Print Grain Index, turned into rms by
 * the sheets' own rule that twice the enlargement adds 22 (SOURCES.md).
 * One step is 0.4 rms on color negative film printed on paper. Slides are viewed without
 * the contrast of a print, so their rms counts 0.29, black and white 0.65. */
enum { GRAIN_MAX=40 };
static const struct { const char *part; uint8_t grain,sheet; } stock_grain[]={   /* sheet: read from a data sheet */
    {"Portra 800 Push 2",19,0},{"Portra 800 Push 1",15,0},
    {"Portra 160",6,1},{"Portra 400",8,1},{"Portra 800",11,1},{"Ektar",4,1},{"Gold",9,1},{"Ultra Max",10,1},
    {"Superia",10,1},{"C200",10,1},{"Natura 1600",17,1},{"400H",10,1},{"Vista",10,1},{"Centuria",10,1},{"VX 400",10,1},
    {"Velvia 50",7,1},{"Ektachrome",6,1},{"Kodachrome 64",7,1},{"Tri-X",28,1},{"T-Max",16,1},{"Trichrome",28,1},
    /* No sheet read. Taken from a film of the same kind and speed. */
    {"Color Plus",9,0},{"500T",11,0},{"800T",11,0},{"200T",9,0},{"250D",9,0},{"50D",4,0},{"Fortia",7,0},{"Agfa Ultra",10,0},
    {"400T",10,0},{"Elite Color",10,0},{"Pro 160C",6,0},{"800Z",11,0},{"Reala",6,0},
    {"X-TRA 800",11,0},{"X-TRA",10,0},{"Redscale",9,0},{"Velvia",8,0},{"Provia 400",11,0},
    {"Provia",7,0},{"Astia",7,0},{"Sensia",7,0},{"Kodachrome",7,0},{"Elite Chrome",9,0},
    {"ExtraColor",7,0},{"Precisa",7,0},{"X-Pro",9,0},{"T-MAX P3200",40,0},{"T-MAX",16,0},
    {"BW400CN",16,0},{"Delta 400",20,0},{"HPS",32,0},{"XP2",16,0},{"Acros",13,0},
    {"Neopan",35,0},{"APX",15,0},{"Retro",15,0},{"Ortho",13,0},{"UltraMax",10,0},
    {"Verita",9,0},
    {"HP5",28,0},{"FP4",17,0},{"Delta 100",13,0},{"Delta 3200",40,0},{"Pan F",13,0},{"Infrared",28,0},
};
/* Grain of a stock at an age. Fog is made of extra grains: noise goes with the square root of
 * density. Kodak measured 0.069 fog per 100 mR (US6811963), a normal store gives 88 mR a year. */
static int own_grain(const char *name,int years) {
    int row=aging_row(name),rate=row<0?100:stock_aging[row].rate;
    for(unsigned i=0;i<sizeof(stock_grain)/sizeof(*stock_grain);i++) if(has_part(name,stock_grain[i].part)) {
        int fog=61*years*rate/100;                          /* thousandths of density */
        if(fog>1000) fog=1000;
        int g=stock_grain[i].grain*root(10000+fog*100/7)/100;     /* 0.7 is a gray card above the base */
        return g>GRAIN_MAX?GRAIN_MAX:g;
    }
    return 0;
}
/* Visible noise against tone, in 1/100 of a level for rms 4: the negative's noise through
 * the print (docs, shape.py). Black and white are clean. */
static const uint8_t grain_tone[17]={0,32,61,91,116,130,148,152,157,154,146,142,134,126,107,67,0};
/* Per tone band: alpha of white or black for one unit of noise, in 1/65536. The strength is
 * that of a full size photo viewed 1:1, where a pixel is 5.4 um of film. */
enum { NOISE=128, NOISE_SD=52 };
static void grain_bands(uint32_t up[16],uint32_t down[16],int grain) {
    for(int i=0;i<16;i++) {
        int v=i*16+8;
        unsigned level=(unsigned)(grain_tone[i]+grain_tone[i+1])/2*grain*24/100;  /* 1/100 level, one sd */
        up[i]=level*255*655/(NOISE_SD*(255-v));
        down[i]=level*255*655/(NOISE_SD*v);
    }
}
/* Sum of eight random numbers: close to a bell curve. */
static void grain_noise(int8_t *noise) {
    uint32_t s=0x1d872b41;
    for(int i=0;i<NOISE*NOISE;i++) {
        int sum=4;
        for(int k=0;k<8;k++) {s^=s<<13;s^=s>>17;s^=s<<5;sum+=(int)((s>>12)&63)-32;}
        noise[i]=sum>127?127:sum<-127?-127:sum;
    }
}
/* White or black with its strength: 1 to 127 is white, -1 to -127 black. */
static int grain_code(int n,uint32_t up,uint32_t down) {
    int a=((unsigned)(n<0?-n:n)*(n<0?down:up)+32768)>>16;
    if(a>127) a=127;
    return n<0?-a:a;
}
static uint32_t grain_color(int code) {
    return code>0?(uint32_t)code<<24|0x00ffffff:(uint32_t)-code<<24;
}
