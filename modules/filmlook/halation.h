#pragma once
#include "grain.h"
/* Idle FHD only. Reduce the central 900x504 UYVY area to 4x4 cells.
 * Keep this workspace off the worker stack and allocate only on demand. */
enum { HWIDTH=225, HHEIGHT=126, HCELLS=HWIDTH*HHEIGHT };
#include "motion_lcd.h"
struct halo_map {
    uint8_t light[HCELLS], temp[HCELLS], near_glow[HCELLS], far_glow[HCELLS];
    uint8_t alpha[HCELLS*4], previous[HCELLS*4], owned[HCELLS*4];
    int visible;
    int gray,painted_gray;      /* white glow for black and white film */
    int grain;                  /* strength, 0 for none */
    unsigned phase,shift;
    uint32_t up[16],down[16];
    uint8_t luma[HCELLS];
    int8_t code[HCELLS*4],noise[NOISE*NOISE];
    struct motion motion;
};

static void halo_blur(const uint8_t *src,uint8_t *tmp,uint8_t *dst,int radius) {
    /* Separable sliding box with replicated edges. Power of two widths
     * would shift the centre by half a cell, so use odd kernels. */
    int width=2*radius+1;
    /* Modules build for ARMv5TE at -Os: a division here is a libgcc call
     * per cell. sum+radius stays below 256*width, where this ceiling
     * reciprocal gives the exact quotient (tests/halation.c checks it). */
    unsigned reciprocal=(65536u+width-1)/width;
    for(int pass=0;pass<2;pass++) {
        int step=pass?HWIDTH:1, length=pass?HHEIGHT:HWIDTH;
        for(int line=0;line<(pass?HWIDTH:HHEIGHT);line++) {
            int start=pass?line:line*HWIDTH;
            const uint8_t *s=(pass?tmp:src)+start;
            uint8_t *d=(pass?dst:tmp)+start;
            int sum=(radius+1)*s[0];
            for(int k=1;k<=radius;k++) sum+=s[k*step];
            for(int i=0;i<length;i++) {
                d[i*step]=((unsigned)(sum+radius)*reciprocal)>>16;
                int add=i+radius+1, sub=i-radius;
                sum+=s[(add<length?add:length-1)*step]-s[(sub>0?sub:0)*step];
            }
        }
    }
}

static void halo_sample(struct halo_map *h,const volatile uint32_t *frame) {
    for(int y=0;y<HHEIGHT;y++) for(int x=0;x<HWIDTH;x++) {
        const volatile uint32_t *p=frame+(4*y+1)*464+2*x;
        unsigned total=0,sum=0;
        for(int row=0;row<4;row++,p+=464) for(int col=0;col<2;col++) {
            unsigned pair=p[col], l=(pair>>8)&255, r=pair>>24;
            sum+=l+r;
            if(l>195) total+=l>=235?255:(l-195)*6;
            if(r>195) total+=r>=235?255:(r-195)*6;
        }
        h->light[y*HWIDTH+x]=(total+8)>>4;
        h->luma[y*HWIDTH+x]=(sum+8)>>4;
    }
}

static void halo_compute(struct halo_map *h,int level) {
    halo_blur(h->light,h->temp,h->near_glow,1);
    halo_blur(h->near_glow,h->temp,h->far_glow,3);
    for(int i=0;i<HCELLS;i++) {
        int spill=2*h->near_glow[i]+h->far_glow[i]-3*h->light[i];
        h->temp[i]=spill>0?(spill*level+8)>>4:0;
    }
    /* Interpolate to 2x2 tiles. Protect bright cores from interpolation bleed. */
    for(int y=0;y<HHEIGHT*2;y++) for(int x=0;x<HWIDTH*2;x++) {
        int i=(y/2)*HWIDTH+x/2;
        int dx=x==0 || x==2*HWIDTH-1?0:(x&1?1:-1);
        int dy=y==0 || y==2*HHEIGHT-1?0:(y&1?HWIDTH:-HWIDTH);
        int a=9*h->temp[i]+3*(h->temp[i+dx]+h->temp[i+dy])+h->temp[i+dx+dy];
        h->alpha[y*HWIDTH*2+x]=(a*(255-h->light[i])+2048)>>12;
    }
}

static uint32_t halo_color(unsigned a,int gray) {
    if(gray) return (a<<24) | 0x00ffffff;
    /* Strong inner fringe is warmer than the diffuse red tail. */
    return (a<<24) | 0x00ff000a | ((16+a/2)<<8);
}

static uint32_t tile_color(unsigned a,int code,int gray) {
    if(a) return halo_color(a,gray);
    int level=code<0?-code:code;
    if(level<=FAINT) return code?grain_color(code):0;
    return (uint32_t)((level-FAINT)*8-1)<<24 | (code>0?0x00ffffff:0);
}

/* Only paint transparent pixels. A Canon or ML redraw takes precedence. */
static int halo_paint(struct halo_map *h,uint32_t *lcd,int show) {
    int changed=0;
    h->visible=0;
    /* Grain covers every tile. To save time, one row in four gets new grain each time, the
     * other rows are only visited where there is glow. */
    int grain=show?h->grain:0,marks=show && h->motion.kind,tape=marks && h->motion.kind==MOTION_VHS;
    h->phase=(h->phase+1)&3;
    if(!h->phase) h->shift=h->shift*5+2731;
    /* Walk rows and columns: i/(2*HWIDTH) is a library call at -Os. */
    for(int y=0,i=0;y<2*HHEIGHT;y++) {
      int fresh=!grain || (unsigned)(y&3)==h->phase || (marks && h->motion.dirty[y]);
      unsigned shift=h->shift;
      if(tape && fresh) shift=roll(&h->motion,NOISE);     /* tape noise differs on every line */
      const int8_t *noise=h->noise+((y+(h->shift>>7))&(NOISE-1))*NOISE;
      for(int x=0;x<2*HWIDTH;x++,i++) {
        unsigned a=show?h->alpha[i]:0, old=h->owned[i];
        int was=h->code[i],code=was;
        if(!fresh) {
            if(!a && !h->previous[i]) {h->visible|=old;continue;}
        } else {
            code=0;
            if(grain) {
                int band=h->luma[(y/2)*HWIDTH+x/2]>>4;
                code=grain_code(noise[((tape?x>>1:x)+shift)&(NOISE-1)],h->up[band],h->down[band]);
                if(code>FAINT) code=FAINT;
                if(code<-FAINT) code=-FAINT;
            }
            int mark=marks?h->motion.mark[i]:0;
            if(mark) {code=mark;a=0;}
        }
        if(!a && !code && !old) {h->code[i]=0;h->previous[i]=0;continue;}
        uint32_t mine=tile_color(h->previous[i],was,h->painted_gray),next=tile_color(a,code,h->gray);
        uint32_t *tile=lcd+(18+2*y)*960+30+2*x;
        unsigned mask=0;
        for(int j=0;j<4;j++) {
            uint32_t *p=tile+(j/2)*960+j%2;
            if(*p && (!(old&(1<<j)) || *p!=mine)) continue;
            if(*p!=next) { *p=next; changed=1; }
            if(next) mask|=1<<j;
        }
        h->owned[i]=mask;
        h->previous[i]=a;
        h->code[i]=code;
        h->visible|=mask;
      }
    }
    h->painted_gray=h->gray;
    return changed;
}
