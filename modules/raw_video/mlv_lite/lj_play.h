#ifndef LJ_PLAY_H
#define LJ_PLAY_H
#include <stdint.h>
#include <string.h>
/* Two interleaved DC channels, no subsampling, predictor 1. Decode every
 * source sample, retaining just one row and the two column predictors. */
struct play_codes {
    uint16_t fast[256];
    unsigned first[17],count[17],base[17];
    uint8_t symbol[16];
    unsigned present;
};
struct play_jpeg {
    struct play_codes table[2];
    const uint8_t *p,*end;
    unsigned bits,n;
    uint16_t row[2248];
};
static inline unsigned play_pull(struct play_jpeg *j,unsigned n)
{
    while (j->n<n)
    {
        if (j->p==j->end) return 65536;
        unsigned v=*j->p++;
        if (v==255 && (j->p==j->end || *j->p++)) return 65536;
        j->bits=(j->bits<<8)|v;
        j->n+=8;
    }
    j->n-=n;
    return (j->bits>>j->n)&((1u<<n)-1);
}
static inline int play_category(struct play_jpeg *j,const struct play_codes *t)
{
    /* Peek without consuming a marker when the final symbol is short. */
    if (j->n<8 && j->p<j->end && *j->p!=255)
    {
        j->bits=(j->bits<<8)|*j->p++;
        j->n+=8;
    }
    if (j->n>=8)
    {
        unsigned v=t->fast[(j->bits>>(j->n-8))&255];
        if (v) { j->n-=v>>8; return v&255; }
    }
    unsigned code=0;
    for (unsigned i=1;i<=16;i++)
    {
        unsigned b=play_pull(j,1);
        if (b>1) return -1;
        code=2*code+b;
        unsigned k=code-t->first[i];
        if (k<t->count[i]) return t->symbol[t->base[i]+k];
    }
    return -1;
}
static int play_dht(struct play_jpeg *j,const uint8_t *p,unsigned len)
{
    while (len)
    {
        if (len<17 || *p>1) return 0;
        struct play_codes *t=&j->table[*p++];
        if (t->present) return 0;
        unsigned code=0,total=0;
        len-=17;
        for (unsigned i=1;i<=16;i++)
        {
            unsigned n=p[i-1];
            if (code+n>=(1u<<i) || total+n>16 || total+n>len) return 0;
            t->first[i]=code; t->base[i]=total; t->count[i]=n;
            for (unsigned k=0;k<n;k++)
            {
                unsigned cat=p[16+total];
                if (cat>15) return 0;
                t->symbol[total++]=cat;
                if (i<=8)
                    for (unsigned x=0;x<(1u<<(8-i));x++)
                        t->fast[((code+k)<<(8-i))+x]=(i<<8)|cat;
            }
            code=(code+n)*2;
        }
        if (!total) return 0;
        p+=16+total; len-=total; t->present=1;
    }
    return 1;
}
typedef int (*play_line_fn)(void *,unsigned,const uint16_t *,unsigned,unsigned);
static int play_decode(struct play_jpeg *j,const uint8_t *data,unsigned len,
                       unsigned w,unsigned h,play_line_fn line,void *opaque)
{
    if (!j || !data || !line || !w || (w&1) || w>2248 || !h || h>1265 || len<4 ||
        data[0]!=255 || data[1]!=216) return 0;
    memset(j,0,sizeof(*j));
    unsigned precision=0,ids[2]={0},sel[2]={0};
    j->end=data+len;
    j->p=data+2;
    for (;;)
    {
        const uint8_t *p=j->p;
        if (j->end-p<4 || p[0]!=255) return 0;
        unsigned marker=p[1],n=p[2]*256+p[3];
        if (n<2 || n+2>(unsigned)(j->end-p)) return 0;
        j->p+=n+2; p+=4;
        if (marker==196) { if (!play_dht(j,p,n-2)) return 0; }
        else if (marker==195)
        {
            if (precision || n!=14 || p[5]!=2 || p[7]!=17 || p[10]!=17 ||
                p[8] || p[11] || p[6]==p[9] || (unsigned)(p[1]*256+p[2])!=h ||
                (unsigned)(p[3]*256+p[4])!=w/2) return 0;
            precision=p[0]; ids[0]=p[6]; ids[1]=p[9];
            if (precision!=14 && precision!=12 && precision!=10) return 0;
        }
        else if (marker==218)
        {
            if (!precision || n!=10 || p[0]!=2 || p[1]!=ids[0] || p[3]!=ids[1] ||
                p[5]!=1 || p[6] || p[7]) return 0;
            for (unsigned c=0;c<2;c++)
            {
                unsigned v=p[2+c*2];
                if ((v!=0 && v!=16) || !j->table[v>>4].present) return 0;
                sel[c]=v>>4;
            }
            break;
        }
        else return 0;
    }
    unsigned first[2]={1u<<(precision-1),1u<<(precision-1)};
    for (unsigned y=0;y<h;y++)
    {
        for (unsigned x=0;x<w;x++)
        {
            unsigned c=x&1;
            int cat=play_category(j,&j->table[sel[c]]);
            if (cat<0 || (unsigned)cat>precision) return 0;
            int diff=play_pull(j,cat);
            if (diff==65536) return 0;
            if (cat && diff<(1<<(cat-1))) diff-=(1<<cat)-1;
            unsigned sample=(x<2 ? first[c] : j->row[x-2])+diff;
            if (sample>=(1u<<precision)) return 0;
            j->row[x]=sample;
            if (x<2) first[c]=sample;
        }
        if (!line(opaque,y,j->row,w,precision)) return 0;
    }
    /* Only the recorder's zero padding to a four-byte boundary may
     * follow EOI. Do not accept an embedded JPEG in a damaged block. */
    if (j->end-j->p<2 || j->end-j->p>5 || j->p[0]!=255 || j->p[1]!=217) return 0;
    j->p+=2;
    while (j->p<j->end) if (*j->p++) return 0;
    return 1;
}
#endif
