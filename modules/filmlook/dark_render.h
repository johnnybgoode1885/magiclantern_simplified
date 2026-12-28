#pragma once
/* Single-shot Filmlook development. The camera and host replay share everything
 * from the decoder's packed output through the final JPEG byte. */
#include "dark_settings.h"

static inline void dark_pixel(const void *context,int *r,int *g,int *b)
{
    const struct look *l=context;
    if (!l->mono && !l->strength && !l->expired && !l->warmth && !l->saturation && !l->contrast) return;
    int x[3]={(*r*32+127)/255,(*g*32+127)/255,(*b*32+127)/255};
    int y=(306*x[0]+601*x[1]+117*x[2]+512)>>10;
    if (l->mono) x[0]=x[1]=x[2]=l->expired?aged(l->age[1],y):y;
    else film_adjust(x,y,l);
    *r=(limit(x[0],0,512)*255+16)>>5;
    *g=(limit(x[1],0,512)*255+16)>>5;
    *b=(limit(x[2],0,512)*255+16)>>5;
}

#define HF_PIXEL dark_pixel
#define HJ_FILMLOOK
#include "../silent/burst/hdrplus_session.h"
#undef HJ_FILMLOOK
#undef HF_PIXEL

enum { DARK_W=6720, DARK_H=4480, DARK_ROW=6896, DARK_X=8, DARK_Y=4,
       DARK_STRIDE=DARK_ROW*14/16, DARK_BYTES=(4544+DARK_Y)*DARK_STRIDE*2 };

#include "dark_effects.h"

struct dark_frame {
    struct cr2_bayer raw;
    struct cr2_photo meta;
    struct dark_grade film;
    struct hf_look look;
    struct hj_writer jpeg;
    const uint16_t *packed;
    int (*stop)(void);
    unsigned progress;
};

/* 5D4 ColorData v13. Use the file's tungsten preset, or interpolate
 * daylight and cloudy in reciprocal temperature for the 5500 K stocks. */
static int dark_balance(const struct cr2_input *in,int kelvin,uint16_t balance[3])
{
    uint8_t bytes[40];
    uint32_t exif,canon,offset;
    if (!cr2_read_at(in,4,bytes,4) ||
        !cr2_ifd_entry(in,cr2_u32(bytes),0x8769,4,1,&exif) ||
        !cr2_ifd_entry(in,exif,0x927c,7,4,&canon) ||
        !cr2_ifd_entry(in,canon,0x4001,3,0x99,&offset) ||
        offset>in->size || in->size-offset<0x99*2 ||
        !cr2_read_at(in,offset+0x85*2,bytes,sizeof(bytes))) return 0;
    if (kelvin!=3200 && kelvin!=5500) return 0;
    if (kelvin==3200 ? cr2_u16(bytes+38)!=3200 :
        cr2_u16(bytes+8)!=5200 || cr2_u16(bytes+28)!=6000) return 0;
    for (int c=0;c<3;c++) {
        const uint8_t *v=bytes+(c==2?6:c*2);
        unsigned value=kelvin==3200?cr2_u16(v+30):(13*cr2_u16(v)+9*cr2_u16(v+20)+11)/22;
        if (value<128 || value>8192 || (c==1 && value!=1024)) return 0;
        balance[c]=value;
    }
    return 1;
}

static int dark_header(struct dark_frame *d,const struct cr2_input *in)
{
    struct cr2_bayer *a=&d->raw;
    struct cr2_photo *p=&d->meta;
    if (!cr2_open_bayer(a,in) || !cr2_photo_info(a,p)) return 0;
    if (d->film.kelvin && !dark_balance(in,d->film.kelvin,p->balance)) return 0;
    return a->width==6880 && a->height==4544 && a->components==4 &&
        a->scan_width==13760 && a->scan_height==2272 &&
        a->full_slices==1 && a->slice_width==3440 && a->last_slice==3440 &&
        p->model==0x80000349 && p->width==DARK_W && p->height==DARK_H &&
        p->x>=HS_MARGIN+HS_BORDER+16 && !((p->x|p->y)&1) && p->iso<=102400 &&
        p->balance[1]==1024 && p->balance[0]>=128 && p->balance[2]>=128 &&
        p->balance[0]<=8192 && p->balance[2]<=8192;
}

/* The decoder packs MSB first into little-endian halfwords. Read only the
 * requested row. The returned level is scaled by four like HDR+ wide RAW. */
static inline unsigned dark_sample(const uint16_t *row,unsigned x)
{
    unsigned bit=(x+DARK_X)*14, i=bit>>4;
    uint32_t bits=((uint32_t)row[i]<<16)|row[i+1];
    return ((bits<<(bit&15))>>16)&0xfffc;
}

static int dark_rows(void *context,unsigned y,unsigned count,uint16_t *out)
{
    struct dark_frame *d=context;
    if (y>=DARK_H || count>DARK_H-y || d->stop()) return 0;
    d->progress=count==HF_SMALL ? 5+y*15/DARK_H : 20+y*78/DARK_H;
    for (unsigned j=0;j<count;j++) {
        const uint16_t *row=d->packed+(y+j+DARK_Y+d->meta.y)*DARK_STRIDE;
        for (unsigned x=0;x<DARK_W;x++) *out++=dark_sample(row,x+d->meta.x);
    }
    return 1;
}

/* Use the same masked sensor band and noise units as the quick merge. */
static int dark_levels(struct dark_frame *d,struct hf_photo *f)
{
    uint64_t total=0, square=0, n=0;
    for (unsigned y=0;y<DARK_H;y+=5) {
        const uint16_t *row=d->packed+(y+DARK_Y+d->meta.y)*DARK_STRIDE;
        for (unsigned x=HS_MARGIN;x<d->meta.x-HS_BORDER;x++) {
            unsigned v=dark_sample(row,x)>>2;
            total+=v; square+=v*v; n++;
        }
    }
    if (n<4096) return 0;
    unsigned black=(total+n/2)/n;
    uint64_t var=(square*n-total*total)/n*16/n;
    if (black<64 || black>4096 || var>(1u<<20)) return 0;
    f->black=black*4;
    f->read_var=(var?var:1)*16;
    return 1;
}

static int dark_render(struct dark_frame *d,void *work)
{
    const struct cr2_photo *p=&d->meta;
    struct hf_photo f={
        .width=DARK_W,.height=DARK_H,.white=p->white*4,
        .balance={p->balance[0],p->balance[1],p->balance[2]},
        .shot_gain=(p->iso*9626u/1000u)*4,.shots=1,.max_lift=256,
        .context=d,.read=dark_rows
    };
    memcpy(f.colour,hs_colour,sizeof(hs_colour));
    d->look.pixel_context=&d->film.look;
    d->look.emit=NULL;
    if (d->film.grain || d->film.halo) {
        struct dark_effects *e=(void *)((uint8_t *)work+dark_base());
        e->out=&d->jpeg;
        e->stop=d->stop;
        e->halo=d->film.halo;
        e->grain=d->film.grain;
        e->gray=d->film.gray;
        e->part=e->x=e->rows=e->skip=e->done=0;
        if (e->grain) {
            e->noise.seed=0x1d872b41u^p->seconds;
            photo_tile(&e->noise,e->gray);
            photo_strength(&e->noise,e->grain);
        }
        d->look.emit=dark_emit;
        d->look.effects=e;
    }
    if (!dark_levels(d,&f) || !hf_analyse(&d->look,&f,work) || d->stop()) return 0;
    hj_begin(&d->jpeg,DARK_W,DARK_H,94,p);
    return hf_render(&d->look,&f,&d->jpeg) && !d->stop() && hj_end(&d->jpeg);
}
