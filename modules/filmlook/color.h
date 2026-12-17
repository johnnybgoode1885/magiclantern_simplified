#pragma once
#include <stdint.h>
#include <string.h>
#include "stocks.h"
enum { STOCKS=sizeof(stocks)/sizeof(*stocks), SONY=sizeof(recipes)/sizeof(*recipes),
       MAX_GRID=33, MAX_SAMPLES=MAX_GRID*MAX_GRID*MAX_GRID };

struct lut { int n; const unsigned char (*rgb)[3]; };
static int clamp8(int v) {return v<0 ? 0 : v>255 ? 255 : v;}

#include "minolta.h"
enum { BUILTINS=STOCKS+SONY+MINOLTA_COUNT };

static void sony_table(unsigned index, unsigned char out[729][3])
{
    const struct recipe *p=recipes+index;
    for(int i=0;i<729;i++) {
        int a=p->a*23, g=p->g*20;
        int x[3]={(i%9)*(1000+a-g/2), (i/9%9)*(1000+g), (i/81)*(1000-a-g/2)};
        int y=(213*x[0]+715*x[1]+72*x[2]+500)/1000;
        for(int j=0;j<3;j++) {
            int v=y+(x[j]-y)*p->factor*(100+p->sat*18)/10000;
            v=4000+(v-4000)*(100+p->con*12)/100;
            if (p->sepia) v=v*(j==0 ? 109 : j==1 ? 98 : 80)/100;
            out[i][j]=clamp8((v*255+4000)/8000);
        }
    }
}

/* Share the existing scratch grid across both recipe families. */
static void recipe_table(unsigned key, unsigned char out[729][3])
{
    if(key<SONY) sony_table(key,out);
    else minolta_table(key-SONY,out);
}

static int mix8(int a,int b,int t) {return (a*(256-t)+b*t+128)>>8;}
static uint32_t grade(struct lut table, int r,int g,int b,int strength)
{
    int n=table.n, orig[3]={r,g,b}, f[3], base=0;
    for(int j=2;j>=0;j--) {
        int pos=(orig[j]*(n-1)*256+127)/255;
        int lo=pos>>8;
        if (lo==n-1) lo--;
        f[j]=pos-lo*256;
        base=base*n+lo;
    }
    uint32_t pixel=0xff000000;
    for(int c=0;c<3;c++) {
        int z[2];
        for(int k=0;k<2;k++) {
            const unsigned char (*p)[3]=table.rgb+base+k*n*n;
            z[k]=mix8(mix8(p[0][c],p[1][c],f[0]),mix8(p[n][c],p[n+1][c],f[0]),f[1]);
        }
        pixel|=(uint32_t)mix8(orig[c],mix8(z[0],z[1],f[2]),strength)<<(16-8*c);
    }
    return pixel;
}

/* Unit-domain .cube, fixed point, red changes fastest. Parse only a private NUL-terminated copy. */
static char *space(char *p) {while(*p==' '||*p=='\t'||*p=='\r') p++;return p;}
static int decimal(char **at,int domain)
{
    char *p=space(*at);
    if (*p=='+') p++;
    int whole=0, digits=0, frac=0, div=1;
    while(*p>='0'&&*p<='9') {
        whole=whole*10+*p++-'0';
        if(whole>1) return -1;
        digits++;
    }
    if(*p=='.') {
        p++;
        while(*p>='0'&&*p<='9') {
            if(div<1000000) {frac=10*frac+*p-'0';div*=10;}
            else if((whole||domain>=0) && *p!='0') return -1;
            digits++;p++;
        }
    }
    if(!digits || (whole && frac) || (*p && space(p)==p)) return -1;
    if(domain>=0 && (whole*255!=domain || frac)) return -1;
    *at=p;
    return whole*255+(frac*255+div/2)/div;
}
static int parse_cube(char *p,unsigned char out[][3])
{
    int n=0, rows=0;
    while (*p) {
        char *line=p;
        while (*p && *p!='\n') p++;
        if(*p) *p++=0;
        char *comment=strchr(line,'#');
        if(comment) *comment=0;
        line=space(line);
        if(!*line) continue;
        if(!strncmp(line,"TITLE",5) && line[5]==' ' && !rows) continue;
        if(!strncmp(line,"LUT_3D_SIZE",11) && space(line+11)!=line+11 && !n) {
            char *q=space(line+11);
            while(*q>='0' && *q<='9') {
                n=n*10+*q++-'0';
                if(n>MAX_GRID) return 0;
            }
            if(*space(q)||n<2) return 0;
            continue;
        }
        int domain=-1;
        if(!strncmp(line,"DOMAIN_MIN",10)) domain=0;
        if(!strncmp(line,"DOMAIN_MAX",10)) domain=255;
        if(domain>=0) {
            if(rows||space(line+10)==line+10) return 0;
            line+=10;
        } else if(rows>=n*n*n) return 0;
        for(int c=0;c<3;c++) {
            int v=decimal(&line,domain);
            if(v<0 || (domain>=0 && v!=domain)) return 0;
            if(domain<0) out[rows][c]=v;
        }
        if(*space(line)) return 0;
        if(domain<0) rows++;
    }
    return rows==n*n*n ? n : 0;
}
