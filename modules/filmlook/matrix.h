#pragma once
#include "color.h"
#include "expired.h"
/* Least-squares chroma and luma slopes over an orthogonal YUV grid.
 * Keep black fixed. The hardware has no per-pixel 3D LUT in this mode.
 * Calculate only the change from identity to cancel 8-bit roundoff. */
static void fit_matrix(int16_t dst[9],struct lut lut,int strength,int warmth,int saturation,int contrast,const int16_t (*age)[AGE_NODES]) {
    int sums[9]={0},norm[3]={0};
    for(int y=64;y<=192;y+=64) for(int u=-24;u<=24;u+=24) for(int v=-24;v<=24;v+=24) {
        int x[3]={y,u,v};
        int r=y+((359*v+128)>>8),g=y-((88*u+183*v+128)>>8),b=y+((454*u+128)>>8);
        int in[3]={r+4*warmth+(r-y)*saturation/64,g+(g-y)*saturation/64,b-4*warmth+(b-y)*saturation/64};
        for(int c=0;c<3;c++) in[c]=clamp8(in[c]+(in[c]-128)*contrast/64);
        uint32_t p=grade(lut,in[0],in[1],in[2],strength);
        int out[3]={(p>>16)&255,(p>>8)&255,p&255};
        if(age) for(int c=0;c<3;c++) out[c]=aged(age[c],2*out[c])/2;
        int dr=out[0]-r,dg=out[1]-g,db=out[2]-b;
        int d[3]={77*dr+150*dg+29*db,-43*dr-85*dg+128*db,128*dr-107*dg-21*db};
        for(int j=0;j<3;j++){
            norm[j]+=x[j]*x[j];
            for(int i=0;i<3;i++) sums[3*i+j]+=d[i]*x[j];
        }
    }
    for(int i=0;i<9;i++){
        int n=norm[i%3];
        int change=(sums[i]/32)*256/n;
        int c=(i%4==0?2048:0)+change;
        dst[i]=c>4095?4095:c< -4095?-4095:c;
    }
}
