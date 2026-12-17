/* Offline only. Rebuild the two predictor-1 DC tables from actual residuals.
 * stdin: a single 5D4 LJ92 payload. stdout: smaller JPEG or original bytes.
 * Usage: 5d4_lj_repack WIDTH HEIGHT < original.lj92 > new.lj92 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "../modules/raw_video/mlv_lite/lj_play.h"
enum { MAX_JPEG=0x501000 };
static struct play_jpeg decoder;
/* Host scratch. Verify the entire decoded raster before publishing. */
static uint16_t original[1265][2248];
static uint8_t input[MAX_JPEG+1],result[MAX_JPEG];
struct table {
    unsigned freq[16],length[16],code[16];
};
static struct table tables[2];
static unsigned used,buffer,pending,emit,precision,first[2];

static void make_table(struct table *t,uint8_t *p)
{
    /* Merge the two lightest sets. Include a dummy leaf of zero weight
     * so no transmitted code consists entirely of ones. At most 15 bits. */
    unsigned weight[16],set[16];
    for (unsigned i=0;i<16;i++) {
        weight[i]=i==15 ? 0 : t->freq[i]+1;
        set[i]=1u<<i;
    }
    for (unsigned n=16;n>1;n--) {
        unsigned a=16,b=16;
        for (unsigned i=0;i<16;i++) if (set[i]) {
            if (a==16 || weight[i]<weight[a]) { b=a; a=i; }
            else if (b==16 || weight[i]<weight[b]) b=i;
        }
        set[a]|=set[b]; set[b]=0; weight[a]+=weight[b];
        for (unsigned i=0;i<16;i++) if (set[a]&(1u<<i)) t->length[i]++;
    }
    unsigned code=0,pos=16;
    for (unsigned len=1;len<=16;len++) {
        code<<=1;
        for (unsigned i=0;i<15;i++) if (t->length[i]==len) {
            p[len-1]++; p[pos++]=i; t->code[i]=code++;
        }
    }
}
static int put_bits(unsigned v,unsigned n)
{
    buffer=(buffer<<n)|v;
    pending+=n;
    while (pending>=8) {
        if (used>MAX_JPEG-2) return 0;
        unsigned byte=(buffer>>(pending-=8))&255;
        result[used++]=byte;
        if (byte==255) result[used++]=0;
    }
    return 1;
}
static int row(void *unused,unsigned y,const uint16_t *p,unsigned w,unsigned bits)
{
    (void)unused;
    if (emit==2) return bits==precision && !memcmp(original[y],p,w*sizeof(*p));
    if (!emit) memcpy(original[y],p,w*sizeof(*p));
    if (!y) { precision=bits; first[0]=first[1]=1u<<(bits-1); }
    for (unsigned x=0;x<w;x++) {
        unsigned c=x&1;
        int diff=(int)p[x]-(int)(x<2 ? first[c] : p[x-2]);
        if (x<2) first[c]=p[x];
        unsigned mag=diff<0 ? -diff : diff;
        unsigned cat=mag ? 32-__builtin_clz(mag) : 0;
        struct table *t=&tables[c];
        if (!emit) t->freq[cat]++;
        else if (!put_bits(t->code[cat],t->length[cat]) ||
                 !put_bits(diff<0 ? (1<<cat)-1+diff : diff,cat)) return 0;
    }
    return 1;
}
int main(int argc,char **argv)
{
    if (argc!=3) return 2;
    unsigned w=strtoul(argv[1],NULL,10),h=strtoul(argv[2],NULL,10);
    unsigned bytes=fread(input,1,sizeof input,stdin);
    if (ferror(stdin) || bytes>MAX_JPEG ||
        !play_decode(&decoder,input,bytes,w,h,row,NULL)) return 1;
    uint8_t sof[]={255,195,0,14,precision,h>>8,h,w>>9,w/2,2,1,17,0,2,17,0,
                   255,218,0,10,2,1,0,2,16,1,0,0};
    memcpy(result,"\xff\xd8\xff\xc4\x00\x42",6);
    result[38]=1;
    /* MLV App uses one lookup for both channels. Mirror the combined
     * histogram as the existing 5D4 fitted table does. */
    for (unsigned i=0;i<15;i++) {
        tables[0].freq[i]+=tables[1].freq[i];
        tables[1].freq[i]=tables[0].freq[i];
    }
    make_table(&tables[0],result+7); make_table(&tables[1],result+39);
    memcpy(result+70,sof,sizeof sof);
    used=70+sizeof sof;
    emit=1;
    int ok=play_decode(&decoder,input,bytes,w,h,row,NULL);
    if (pending) ok=ok && put_bits((1u<<(8-pending))-1,8-pending);
    if (!ok || used+2>=bytes) return fwrite(input,1,bytes,stdout)!=bytes;
    result[used++]=255; result[used++]=217;
    emit=2;
    if (!play_decode(&decoder,result,used,w,h,row,NULL)) return 1;
    return fwrite(result,1,used,stdout)!=used;
}
