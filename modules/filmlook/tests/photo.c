/* Pixels of the photo grain on a PC. cc -O2 -fsanitize=address,undefined tests/photo.c -lm */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../grain.h"
#include "../photo_grain.h"
static struct photo_grain g;
static double sd(const int *v,int n){double s=0,q=0;for(int i=0;i<n;i++){s+=v[i];q+=(double)v[i]*v[i];}s/=n;return sqrt(q/n-s*s);}
int main(void) {
    enum {W=PHOTO_PITCH,R=640};
    uint32_t *im=malloc(W*2*(R+1));
    assert(im);
    photo_tile(&g,0);g.seed=7;
    int *t=malloc(256*128*sizeof(int));
    for(int y=0;y<128;y++) for(int x=0;x<256;x++) t[y*256+x]=(int8_t)(g.tile[y][x/2]>>(x&1?16:0));
    printf("tile sd %.1f (want %d)\n",sd(t,32768),PHOTO_SD);
    assert(fabs(sd(t,32768)-PHOTO_SD)<1.5);
    int *l=malloc(W*R*sizeof(int)),*u=malloc(W*R*sizeof(int)),*v=malloc(W*R*sizeof(int));
    for(int grain=4;grain<=40;grain+=6) for(int tone=0;tone<256;tone+=tone==0?40:tone==240?15:40) {
        photo_strength(&g,grain);
        uint32_t w=tone*0x01000100u;
        for(int i=0;i<W/2*(R+1);i++) im[i]=w;
        photo_rows(&g,im,W,R);
        double mean=0,near=0;
        for(int y=0;y<R;y++) for(int x=0;x<W;x++) {
            uint32_t q=im[(y*W+x)/2];
            l[y*W+x]=x&1?q>>24:q>>8&255;mean+=l[y*W+x];
            u[(y*W+x)/2]=(int8_t)q;v[(y*W+x)/2]=(int8_t)(q>>16);
        }
        for(int i=0;i<W/2;i++) assert(im[W/2*R+i]==w);           /* nothing after the last row */
        mean/=W*R;
        double tone_at=grain_tone[tone>>4]+(grain_tone[(tone>>4)+1]-grain_tone[tone>>4])*(tone&15)/16.;
        double want=tone_at/1000*grain*2.047,got=sd(l,W*R);
        for(int y=0;y<R;y++) for(int x=1;x<W;x++) near+=(l[y*W+x]-mean)*(l[y*W+x-1]-mean);
        double uv=0;for(int i=0;i<W*R/2;i++) uv+=u[i]*v[i];
        if(want>1.5) assert(fabs(uv/(W*R/2)/(sd(u,W*R/2)*sd(v,W*R/2)))<.1);   /* blue and red apart */
        near/=(double)W*R*got*got+1e-9;
        if(grain==10 || tone==120) printf("grain %2d tone %3d: %.2f levels, want %.2f, mean %+.2f, neighbor %.2f, color %.2f %.2f\n",
            grain,tone,got,want,mean-tone,near,sd(u,W*R/2),sd(v,W*R/2));
        if(tone>=40 && tone<=240 && want>1.5) {assert(fabs(got/want-1)<.08);assert(fabs(mean-tone)<.35);assert(near>.6 && near<.85);}
        if(!tone || tone==255) assert(got<.7);
    }
    /* gray looks stay gray, odd widths stay inside, the same tile piece does not repeat */
    photo_tile(&g,1);photo_strength(&g,20);
    for(int i=0;i<W/2*(R+1);i++) im[i]=0x80f08010u;
    photo_rows(&g,im,6696,R);
    for(int y=0;y<R;y++) for(int x=0;x<W/2;x++) {
        uint32_t q=im[y*W/2+x];
        assert((q&0x00ff00ff)==0x00f00010);
        if(x>=6696/2) assert(q==0x80f08010u);
    }
    double worst=0;
    for(int dx=256;dx<=2048;dx+=256) {
        double c=0,n=0;
        for(int y=0;y<R;y++) for(int x=0;x+dx/2<6696/2;x++) {
            int a=(int)(im[y*W/2+x]>>24)-128,b=(int)(im[y*W/2+x+dx/2]>>24)-128;c+=a*b;n+=a*a;
        }
        if(fabs(c/n)>worst) worst=fabs(c/n);
    }
    printf("repeat between blocks %.3f\n",worst);
    assert(worst<.12);
    free(im);free(t);free(l);free(u);free(v);
    puts("photo grain ok");
}
