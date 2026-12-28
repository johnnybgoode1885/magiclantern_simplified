#pragma once
#include "photo_grain.h"
#include "photo_halo.h"

/* Stage the finished JPEG blocks as the signed UYVY used by Filmlook.
 * Two blur passes plus interpolation need three 32-row cells on each
 * side. Preserve the unmodified overlap for the next window. */
enum { DR_BAND=256, DR_PAD=96, DR_PAIRS=PHOTO_PITCH/2 };
struct dark_effects {
    struct hj_writer *out;
    int (*stop)(void);
    int halo,gray,grain;
    unsigned part,x,rows,skip,done;
    int16_t block[6][64] __attribute__((aligned(4)));
    struct photo_grain noise;
    struct photo_glow glow;
    uint32_t pixels[(DR_BAND+2*DR_PAD)*DR_PAIRS];
    uint32_t tail[2*DR_PAD*DR_PAIRS];
};

static uint32_t *dark_process(struct dark_effects *e,unsigned n,int last)
{
    uint32_t *start=e->pixels+e->skip*DR_PAIRS;
    if (!last) memcpy(e->tail,start+(n-DR_PAD)*DR_PAIRS,sizeof(e->tail));
    if (e->halo) photo_halation(&e->glow,e->pixels,DARK_W,e->rows,e->halo,e->gray);
    if (e->grain) photo_rows(&e->noise,start,DARK_W,n);
    return start;
}

static int dark_flush(struct dark_effects *e,int last)
{
    unsigned n=last?e->rows-e->skip:DR_BAND;
    uint32_t *start=dark_process(e,n,last);
    for (unsigned y=0;y<n;y+=16) {
        if (e->stop()) return 0;
        for (unsigned x=0;x<DR_PAIRS;x+=8) {
            const uint32_t *p=start+y*DR_PAIRS+x;
            for (unsigned j=0;j<16;j++) for (unsigned i=0;i<8;i++) {
                uint32_t v=p[j*DR_PAIRS+i];
                int16_t *l=e->block[2*(j/8)+i/4]+8*(j%8)+2*(i%4);
                l[0]=((int)(v>>8&255)-128)*16;
                l[1]=((int)(v>>24)-128)*16;
                if (j&1) {
                    uint32_t u=p[(j-1)*DR_PAIRS+i];
                    e->block[4][j/2*8+i]=((int8_t)v+(int8_t)u)*8;
                    e->block[5][j/2*8+i]=((int8_t)(v>>16)+(int8_t)(u>>16))*8;
                }
            }
            for (unsigned k=0;k<6;k++) hj_block(e->out,k<4?0:k-3,e->block[k]);
            if (e->out->failed) return 0;
        }
    }
    e->done+=n;
    if (!last) {
        memcpy(e->pixels,e->tail,sizeof(e->tail));
        e->skip=DR_PAD;
        e->rows=2*DR_PAD;
    }
    return 1;
}

static int dark_emit(void *context,unsigned channel,const int16_t *block)
{
    struct dark_effects *e=context;
    if (channel!=(e->part<4?0:e->part-3)) return 0;
    memcpy(e->block[e->part++],block,sizeof(e->block[0]));
    if (e->part<6) return 1;
    e->part=0;
    for (unsigned j=0;j<16;j++) for (unsigned i=0;i<8;i++) {
        const int16_t *l=e->block[2*(j/8)+i/4]+8*(j%8)+2*(i%4);
        unsigned k=j/2*8+i;
        uint32_t u=limit((e->block[4][k]+8)>>4,-128,127)&255;
        uint32_t v=limit((e->block[5][k]+8)>>4,-128,127)&255;
        uint32_t a=clamp8((l[0]+2056)>>4),b=clamp8((l[1]+2056)>>4);
        e->pixels[(e->rows+j)*DR_PAIRS+e->x+i]=u|(a<<8)|(v<<16)|(b<<24);
    }
    e->x+=8;
    if (e->x<DR_PAIRS) return 1;
    e->x=0;
    e->rows+=16;
    int last=e->done+e->rows-e->skip==DARK_H;
    return (!last && e->rows<e->skip+DR_BAND+DR_PAD) || dark_flush(e,last);
}
static unsigned dark_base(void) {return (hf_work_bytes(DARK_W,DARK_H)+7)&~7u;}
static unsigned dark_work_bytes(void) {return dark_base()+sizeof(struct dark_effects);}
