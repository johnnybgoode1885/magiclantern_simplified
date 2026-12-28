#pragma once
#include "color.h"
#include "expired.h"
#define LUCKY_WHITE   512

/* Warmth in steps, saturation and contrast in 64ths, on top of the table.
 * The aging curves come last and count only when expired is set. */
struct look { struct lut lut; int strength,warmth,saturation,contrast,mono,expired,tape; int16_t age[3][AGE_NODES]; };

static int limit(int v,int low,int high) {return v<low?low:v>high?high:v;}

/* Same lookup as grade(), with 8 fractional bits kept. */
static void film_rgb(const struct lut *t,const int in[3],int out[3]) {
    int n=t->n,f[3],base=0;
    for(int j=2;j>=0;j--) {
        int pos=in[j]*(n-1)/2, lo=pos>>8;
        if(lo==n-1) lo--;
        f[j]=pos-lo*256;
        base=base*n+lo;
    }
    for(int c=0;c<3;c++) {
        int z[2];
        for(int k=0;k<2;k++) {
            const unsigned char (*p)[3]=t->rgb+base+k*n*n;
            int a=p[0][c]*(256-f[0])+p[1][c]*f[0];
            int b=p[n][c]*(256-f[0])+p[n+1][c]*f[0];
            z[k]=(a*(256-f[1])+b*f[1]+128)>>8;
        }
        unsigned v=(z[0]*(256-f[2])+z[1]*f[2]+128)>>8;
        out[c]=(v*32897u+(1u<<21))>>22;     /* 255*256 to 512 */
    }
}

static inline void film_adjust(int x[3],int y,const struct look *look) {
    int in[3],film[3];
    for(int c=0;c<3;c++) {
        x[c]+=(x[c]-y)*look->saturation/64+8*look->warmth*(1-c);
        x[c]+=(x[c]-LUCKY_WHITE/2)*look->contrast/64;
        in[c]=limit(x[c],0,LUCKY_WHITE);
    }
    film_rgb(&look->lut,in,film);
    for(int c=0;c<3;c++) x[c]+=((film[c]-x[c])*look->strength+128)>>8;
    if(look->expired) for(int c=0;c<3;c++) x[c]=aged(look->age[c],x[c]);
}
