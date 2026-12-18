/* Expand two groups of eight MSB-first RAW14 samples at a time.
 * Reader 43 wants each sample in bits 15:2 of a little endian halfword.
 * The 7434-byte pitch alternates alignment. Peel one group on each end
 * of odd lines to keep every bulk transfer aligned. */
typedef uint32_t raw_word __attribute__((may_alias));
static inline uint32_t flip16(uint32_t a){return (a>>16)|(a<<16);}
static inline uint32_t pair14(uint32_t a){
    return ((a>>16)|((a<<14)&0xffff0000u))&0xfffcfffcu;
}
static inline void edge14(const uint16_t *p,uint16_t *d){
    unsigned bits=0,used=0;
    for(unsigned x=0;x<8;x++){
        if(used<14){bits=(bits<<16)|*p++;used+=16;}
        used-=14;
        *d++=((bits>>used)&16383)<<2;
    }
}
static void expand14(const uint16_t *src,uint16_t *dst,unsigned rows){
    for(unsigned y=0;y<rows;y++){
        const uint16_t *p=src+y*3717;
        uint16_t *d=dst+y*4096;
        unsigned peel=((uintptr_t)p&2)!=0;
        if(peel){
            edge14(p,d);
            edge14(p+3577,d+4088);
            p+=7;d+=8;
        }
        const raw_word *s=(const raw_word *)p;
        raw_word *out=(raw_word *)d;
        for(unsigned i=0;i<256-peel;i++,s+=7,out+=8){
            unsigned a=flip16(s[0]),b=flip16(s[1]),c=flip16(s[2]),e=flip16(s[3]);
            unsigned f=flip16(s[4]),g=flip16(s[5]),h=flip16(s[6]);
            out[0]=pair14(a);
            out[1]=pair14((a<<28)|(b>>4));
            out[2]=pair14((b<<24)|(c>>8));
            out[3]=pair14((c<<20)|(e>>12));
            out[4]=pair14((e<<16)|(f>>16));
            out[5]=pair14((f<<12)|(g>>20));
            out[6]=pair14((g<<8)|(h>>24));
            out[7]=pair14(h<<4);
        }
    }
}
