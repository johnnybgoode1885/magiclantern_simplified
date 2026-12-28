/* Replay using a real full-size CR2. Only the hardware stage is simulated:
 * pack the reference decoder's samples in the format of the 5D4 chip. */
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include "dark_print.h"
static int read_at(void *ctx,uint32_t off,void *p,unsigned n)
{
    return !fseek(ctx,off,SEEK_SET) && fread(p,1,n,ctx)==n;
}
static int pack(void *ctx,unsigned x,unsigned y,const uint16_t *p,unsigned n)
{
    uint16_t *row=(uint16_t *)ctx+(y+DARK_Y)*DARK_STRIDE;
    for (unsigned i=0;i<n;i++) {
        unsigned bit=(x+i+DARK_X)*14;
        for (int b=13;b>=0;b--,bit++)
            row[bit/16]|=((p[i]>>b)&1)<<(15-bit%16);
        assert((dark_sample(row,x+i)>>2)==p[i]);
    }
    return 1;
}
static int append(void *ctx,const void *data,unsigned n) {return fwrite(data,1,n,ctx)==n;}
static int stop(void) {return 0;}
static int cancel(void) {return 1;}
static int full(void *ctx,const void *data,unsigned n) {return 0;}
int main(int argc,char **argv)
{
    assert(argc==3 || argc==4);
    FILE *f=fopen(argv[1],"rb"); assert(f && !fseek(f,0,SEEK_END));
    struct cr2_input in={f,ftell(f),read_at};
    struct dark_frame *d=calloc(1,sizeof(*d));
    assert(d && dark_header(d,&in));
    uint16_t wb[3]; assert(dark_balance(&in,3200,wb) && dark_balance(&in,5500,wb));
    printf("Scratch %u bytes\n",dark_work_bytes());
    uint16_t *raw=calloc(1,DARK_BYTES);
    assert(raw && cr2_decode_bayer(&d->raw,pack,raw));
    fclose(f);
    if (argc==4) {
        FILE *out=fopen(argv[3],"wbx");
        assert(out && fwrite(&d->meta,sizeof(d->meta),1,out)==1 && fwrite(raw,DARK_BYTES,1,out)==1);
        assert(!fclose(out));
    }
    void *work=malloc(dark_work_bytes());
    d->packed=raw;
    d->jpeg.out=malloc(HJ_BUFFER);
    unsigned char grid[729][3];
    assert(work && d->jpeg.out);
    const char *prints[]={"0","7","clean","grain","halo"};
    for (int i=0;i<5;i++) {
        unsigned s=i==1?7:0;
        print_setup(d,s,grid);
        if (i==2 || i==3) d->film.halo=0;
        if (i==2 || i==4) d->film.grain=0;
        snprintf(d->jpeg.description,sizeof(d->jpeg.description),"%s",stocks[s].name);
        char path[512];
        assert(snprintf(path,sizeof(path),"%s/%s.JPG",argv[2],prints[i])<(int)sizeof(path));
        FILE *out=fopen(path,"wbx");
        assert(out);
        d->jpeg.context=out;d->jpeg.write=append;d->stop=stop;
        assert(dark_render(d,work));
        assert(!fclose(out));
        printf("%s %ux%u %s\n",path,d->meta.width,d->meta.height,stocks[s].name);
    }
    d->stop=cancel;
    assert(!dark_render(d,work));
    d->stop=stop;d->jpeg.write=full;
    assert(!dark_render(d,work));
    free(work);free(d->jpeg.out);free(raw);free(d);
    return 0;
}
