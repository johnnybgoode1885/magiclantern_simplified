/* Host-only packed RAW12 -> SOF3. Predictor 1, two identical DC banks.
 * Assign symbols by ascending category within each prefix length.
 * All per-frame state is local. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* Use a dedicated RAW12 codebook. Keep short prefixes for common
 * residuals, and reserve the final two symbols for unused categories. */
static const uint8_t dht[] = {
    0,1,4,2,3,1,1,1,0,2,0,0,0,0,0,0,
    6,4,5,7,8,3,9,0,2,10,1,12,11,13,14
};
struct symbol { uint32_t bits, length; };

static void build(struct symbol *zero)
{
    unsigned code=0, k=16;
    for (unsigned n=1;n<=16;n++,code<<=1)
        for (unsigned j=0;j<dht[n-1];j++,code++) {
            unsigned b=dht[k++];
            if (b>12) continue;
            if (!b) { zero[0]=(struct symbol){code,n}; continue; }
            unsigned top=1u<<b;
            for (int d=top/2;d<(int)top;d++) {
                zero[d]=(struct symbol){(code<<b)+(unsigned)d,n+b};
                zero[-d]=(struct symbol){(code<<b)+top-1-(unsigned)d,n+b};
            }
        }
}

size_t encode12(const uint8_t *src, size_t bytes, unsigned width, unsigned height,
                uint8_t *dst, size_t cap)
{
    if (!src || !dst || !((width==4096 && height==2160) || (width==4104 && height==2166))
        || bytes!=width*height*3/2 || cap<100) return 0;
    uint8_t hdr[98]={255,216,255,196,0,66};
    memcpy(hdr+7,dht,sizeof dht);
    hdr[38]=1;
    memcpy(hdr+39,dht,sizeof dht);
    const uint8_t scan[]={255,195,0,14,12,height>>8,height,width>>9,width>>1,
        2,1,17,0,2,17,0,255,218,0,10,2,1,0,2,16,1,0,0};
    memcpy(hdr+70,scan,sizeof scan);
    memcpy(dst,hdr,sizeof hdr);
    struct symbol table[8191], *zero=table+4095;
    build(zero);
    size_t pos=sizeof hdr;
    uint32_t acc=0, used=0;
    int above[2]={2048,2048};
    for (unsigned y=0;y<height;y++) {
        int prev[2]={above[0],above[1]};
        for (unsigned x=0;x<width;x+=4,src+=6) {
            unsigned a=src[0]|src[1]<<8, b=src[2]|src[3]<<8, c=src[4]|src[5]<<8;
            int s[4]={a>>4, ((a&15)<<8)|(b>>8), ((b&255)<<4)|(c>>12), c&4095};
            if (!x) { above[0]=s[0]; above[1]=s[1]; }
            /* 12-bit residuals use at most 20 bits each, plus 7 carry bits.
             * Reserve space for stuffing and the final marker. */
            if (cap-pos<32) return 0;
            for (unsigned j=0;j<4;j++) {
                struct symbol v=zero[s[j]-prev[j&1]];
                prev[j&1]=s[j];
                acc=(acc<<v.length)|v.bits;
                used+=v.length;
                while (used>=8) {
                    unsigned byte=(acc>>(used-=8))&255;
                    dst[pos++]=byte;
                    if (byte==255) dst[pos++]=0;
                }
            }
        }
    }
    if (used) {
        uint8_t byte=(acc<<(8-used))|((1u<<(8-used))-1);
        dst[pos++]=byte;
        if (byte==255) dst[pos++]=0;
    }
    dst[pos++]=255; dst[pos++]=217;
    return pos;
}

/* Keep the GBRG phase. Same x=4 y=2 as the uncompressed MLV writer. */
int crop12(const uint8_t *src, size_t bytes, uint8_t *out, size_t size)
{
    if (!src || !out || bytes!=6156u*2166 || size!=6144u*2160) return 0;
    for (unsigned i=0;i<2160;i++)
        memcpy(out+i*6144,src+(i+2)*6156+6,6144);
    return 1;
}
