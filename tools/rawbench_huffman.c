/* Host-only replay of a packed 5D4 prime and full predictor-1 categories.
 * Train on decoded pixels, never upload unvalidated tables. */
#include <stdint.h>
#include <string.h>
#include "../modules/raw_video/mlv_lite/lj_select.h"
#include "../modules/raw_video/mlv_lite/lj_play.h"

struct sample {
    uint16_t packed[LJ_CAPTURE_H][LJ_CAPTURE_PITCH/2];
    unsigned first[2], hist[15], shift, expand;
};

static int collect(void *context,unsigned y,const uint16_t *p,unsigned w,unsigned bits)
{
    struct sample *s=context;
    if (bits!=14) return 0;
    uint32_t buf=0;
    unsigned used=0, pos=0;
    for (unsigned x=0;x<w;x++)
    {
        if (s->expand && p[x]>4095) return 0;
        unsigned val=lj_sample_level(p[x],s->shift);
        int prev=x<2 ? s->first[x] : (unsigned)lj_sample_level(p[x-2],s->shift);
        if (x<2) s->first[x]=val;
        s->hist[lj_category((int)val-prev)]++;
        buf=(buf<<14)|((unsigned)p[x]<<s->expand);
        used+=14;
        if (used>=16) s->packed[y][pos++]=(uint16_t)(buf>>(used-=16));
    }
    return used==0;
}

/* Output: full histogram, selected format, two sample costs, two full costs. */
int measure(const uint8_t *data,unsigned size,unsigned w,unsigned h,unsigned bits,unsigned input_bits,unsigned *out)
{
    static struct sample s;
    struct play_jpeg dec;
    if ((bits!=12 && bits!=14) || w<128 || h<64 || w>LJ_CAPTURE_W || w%8 || h>LJ_CAPTURE_H)
        return 0;
    if (input_bits!=14 && (input_bits!=12 || bits!=12)) return 0;
    s.shift=input_bits-bits;
    s.expand=14-input_bits;
    s.first[0]=s.first[1]=8192;
    memset(s.hist,0,sizeof s.hist);
    if (!play_decode(&dec,data,size,w,h,collect,&s)) return 0;
    memcpy(out,s.hist,sizeof s.hist);
    struct lj_window window={w,h,0,0};
    int format=bits==14 ? LJ_CANON14 : LJ_CANON12;
    out[15]=lj_select_table(&s.packed[0][0],&window,format,out+16,out+17);
    out[18]=lj_table_bits(s.hist,lj_canon);
    const uint32_t *alternative = lj_custom_table(lj_other_table(format));
    out[19] = alternative ? lj_table_bits(s.hist, alternative) : out[18];
    return 1;
}
