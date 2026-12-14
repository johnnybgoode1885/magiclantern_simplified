#pragma once
#include "color.h"
#include "label.h"
enum { W=900,H=506, PITCH=1856 };
struct preview {
    uint32_t *image,*shown,*saved,*table;
    unsigned rows,visible;
    struct lut look;
    int strength,warmth,saturation;
    unsigned char ready[4096];
};

/* Imac1 completed VRAM descriptor. Identical constraints to usbplus/webcam.h. */
static uint32_t source(unsigned canvas) {
    unsigned node=0x3c8e4, d=node+0x50;
    if (RD(node)!=0x43414d49 || RD(node+4)!=0x07000001 || RD(node+8)!=0x26a6c ||
        RD(node+12)!=13 || RD(d)!=0x5652414d || RD(d+12)!=0x08040200 ||
        RD(d+16)!=928 || RD(d+20)!=canvas || RD(d+28)!=d) return 0;
    unsigned a=RD(d+4);
    return (a==0x41678800 || a==0x417a4800 || a==0x418d0800) ? a : 0;
}

static uint32_t rgb_pixel(int y,int u,int v) {
    int l=298*(y-16)+128;
    return 0xff000000u|(clamp8((l+409*v)>>8)<<16)|
           (clamp8((l-100*u-208*v)>>8)<<8)|clamp8((l+516*u)>>8);
}

/* One trilinear interpolation per Y6 U6 V6 bin on a look change.
 * Neutral chroma maps exactly to zero. */
static void prepare(struct preview *v,struct lut lut,int strength,int warmth,int saturation) {
    v->look=lut;v->strength=strength;v->warmth=warmth;v->saturation=saturation;
    for(int i=0;i<4096;i++) v->ready[i]=0;
}
/* Only compute chroma pairs seen in the scene, so switching does not
 * require grading all 262144 bins before the next frame. */
static void fill_row(struct preview *v,int bin) {
    int warmth=v->warmth,saturation=v->saturation;
    for(int i=bin*64;i<(bin+1)*64;i++) {
        uint32_t p=rgb_pixel((i%64)*4+2,(i/64%64)*4-128,(i/4096)*4-128);
        int r=p>>16&255,g=p>>8&255,b=p&255;
        int gray=(r*54+g*183+b*19)>>8;
        r=clamp8(r+warmth*4+((r-gray)*saturation)/8);
        g=clamp8(g+((g-gray)*saturation)/8);
        b=clamp8(b-warmth*4+((b-gray)*saturation)/8);
        v->table[i]=grade(v->look,r,g,b,v->strength);
    }
    v->ready[bin]=1;
}
static unsigned chroma(unsigned c) { return c>=254?63:(c+2)>>2; }
static void render(struct preview *v,const uint32_t *src,unsigned rows,int split,int original) {
    for(unsigned y=0;y<rows;y++) {
        uint32_t *out=v->image+y*W;
        for(unsigned x=0;x<W;x+=2) {
            unsigned pair=src[y*(PITCH/4)+x/2];
            int u=pair&255,cr=pair>>16&255;
            if(original || (split && x<W/2)) {
                out[x]=rgb_pixel(pair>>8&255,u-128,cr-128);
                out[x+1]=rgb_pixel(pair>>24,u-128,cr-128);
            } else {
                unsigned bin=chroma(u)+(chroma(cr)<<6);
                if(!v->ready[bin]) fill_row(v,bin);
                const uint32_t *row=v->table+bin*64;
                out[x]=row[pair>>10&63];
                out[x+1]=row[pair>>26];
            }
        }
        if(split && !original) out[W/2]=0xffffffffu;
    }
}
static void label(uint32_t *image,const char *name) {
    for(int i=0;i<50 && name[i];i++) {
        unsigned c=(unsigned char)name[i];
        if(c<32 || c>126) c='?';
        for(int y=0;y<32;y++) for(int x=0;x<16;x++)
            image[(12+y)*W+16+i*16+x]=glyphs[c-32][y/2]&(128>>(x/2))?0xffffffff:0xff141414;
    }
}
static unsigned offset(unsigned rows) { return (540-rows)/2*960+30; }
/* Adopt external redraws as the new background. Only restore pixels still ours. */
static void present(struct preview *v,uint32_t *screen,unsigned rows) {
    if(v->visible && rows && rows!=v->rows) present(v,screen,0);
    unsigned h=rows?rows:v->rows;
    for(unsigned y=0;y<h;y++) {
        uint32_t *dst=screen+offset(h)+960*y;
        for(int x=0;x<W;x++) {
            unsigned i=W*y+x;
            uint32_t p=dst[x];
            int mine=v->visible && p==v->shown[i];
            if(rows) {
                if(!mine) v->saved[i]=p;
                dst[x]=v->image[i];
            } else if(mine) dst[x]=v->saved[i];
        }
    }
    if(rows) {
        uint32_t *tmp=v->image;v->image=v->shown;v->shown=tmp;
    }
    v->rows=rows;
    v->visible=!!rows;
}
