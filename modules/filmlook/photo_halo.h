#pragma once
/* Canon's developed, signed-chroma UYVY. Work from an immutable highlight
 * map so that no output pixel feeds back into its neighbours. At 6720 wide
 * one cell is 0.48% of the frame. Two binomial passes give sigma one cell. */
enum { GLOW_W=(PHOTO_PITCH+31)/32, GLOW_H=(PHOTO_ROWS+31)/32 };
struct photo_glow {
    uint8_t map[GLOW_H][GLOW_W],tmp[GLOW_H][GLOW_W];
    unsigned sum[GLOW_W];
    int row[GLOW_W+2];
    uint32_t line[PHOTO_PITCH/2];
};

static inline unsigned glow_light(unsigned y) {return y>192?(y-192)*4:0;}

static void glow_map(struct photo_glow *g,uint32_t *at,unsigned w,unsigned h) {
    unsigned nx=(w+31)/32,ny=(h+31)/32;
    for(unsigned j=0;j<ny;j++) {
        PHOTO_TICK();
        unsigned rows=h-j*32<32?h-j*32:32;
        for(unsigned i=0;i<nx;i++) g->sum[i]=0;
        for(unsigned y=0;y<rows;y++) {
            photo_copy(g->line,at+(j*32+y)*(PHOTO_PITCH/2),w/2);
            for(unsigned x=0;x<w/2;x++) {
                uint32_t p=g->line[x];
                g->sum[x/16]+=glow_light(p>>8&255)+glow_light(p>>24);
            }
        }
        for(unsigned i=0;i<nx;i++) {
            unsigned n=rows*(w-i*32<32?w-i*32:32);
            g->map[j][i]=(g->sum[i]+n/2)/n;
        }
    }
    for(int pass=0;pass<2;pass++) {
        for(unsigned j=0;j<ny;j++) for(unsigned i=0;i<nx;i++) {
            uint8_t *r=g->map[j];
            g->tmp[j][i]=(r[i?i-1:0]+2*r[i]+r[i+1<nx?i+1:i]+2)/4;
        }
        for(unsigned j=0;j<ny;j++) for(unsigned i=0;i<nx;i++)
            g->map[j][i]=(g->tmp[j?j-1:0][i]+2*g->tmp[j][i]+g->tmp[j+1<ny?j+1:j][i]+2)/4;
    }
}

/* Add only the excess over the source's own emission. Leave flat bright
 * fields alone. Both pixels share signed U and V, but have separate Y. */
static inline uint32_t glow_pair(uint32_t p,int light,int level,int gray) {
    int a=light-(int)glow_light(p>>8&255),b=light-(int)glow_light(p>>24);
    a=a>0?(a*level+8)/16:0;
    b=b>0?(b*level+8)/16:0;
    int tint=gray?0:(a+b+1)/2;
    uint32_t y=photo_byte(photo_sum(photo_luma(p),a|((uint32_t)b<<16)));
    uint32_t uv=photo_sbyte(photo_sum(photo_low(p),((uint32_t)tint<<16)|(uint16_t)(-tint/2)));
    return y<<8|(uv&0xff00ff);
}

__attribute__((optimize("O2")))
static void photo_halation(struct photo_glow *g,uint32_t *at,unsigned w,unsigned h,int level,int gray) {
    if(level<1 || level>3 || !w || (w&1) || w>PHOTO_PITCH || !h || h>PHOTO_ROWS) return;
    glow_map(g,at,w,h);
    int nx=(w+31)/32,ny=(h+31)/32;
    for(unsigned y=0;y<h;y++) {
        if(!(y%PHOTO_BAND)) PHOTO_TICK();
        int j=(y+16)/32,f=(y+16)%32,lit=0;
        for(int i=0;i<nx;i++) {
            int v=g->map[j?j-1:0][i]*(32-f)+g->map[j<ny?j:ny-1][i]*f;
            g->row[i+1]=v;
            lit|=v;
        }
        if(!lit) continue;
        g->row[0]=g->row[1];g->row[nx+1]=g->row[nx];
        uint32_t *p=at+y*(PHOTO_PITCH/2);
        for(unsigned x=0;x<w/2;) {
            unsigned i=(x+8)/16,k=(x+8)%16,n=16-k;
            if(n>w/2-x) n=w/2-x;
            int left=g->row[i],right=g->row[i+1];
            if(left || right) {
                int d=right-left,v=left*32+(2*(int)k+1)*d;
                photo_copy(g->line,p+x,n);
                for(unsigned q=0;q<n;q++,v+=2*d)
                    g->line[q]=glow_pair(g->line[q],(v+512)/1024,level,gray);
                photo_copy(p+x,g->line,n);
            }
            x+=n;
        }
    }
}
