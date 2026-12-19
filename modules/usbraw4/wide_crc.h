#ifndef WIDE_CRC_H
#define WIDE_CRC_H
#include <stdint.h>
/* IEEE CRC32, reflected, zlib initial/return convention. Initialize once before
 * sharing. Caller owns coherent data, including the final partial word. */
struct wcrc_tables { uint32_t t[8][256]; };
static inline void wcrc_init(struct wcrc_tables *s)
{
    for(unsigned i=0;i<256;i++){
        uint32_t x=i;
        for(unsigned r=0;r<8;r++){
            for(unsigned j=0;j<8;j++) x=(x>>1)^(0xedb88320u & (0u-(x&1)));
            s->t[r][i]=x;
        }
    }
}
/* Only called on 4-byte aligned input. One word load instead of four byte
 * loads matters on the uncached fio_malloc buffers that are checksummed. */
static inline uint32_t wcrc_word(const uint8_t *p)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    uint32_t x;
    __builtin_memcpy(&x, __builtin_assume_aligned(p, 4), 4);
    return x;
#else
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
#endif
}
static inline uint32_t wcrc_four(const uint32_t t[][256],uint32_t x)
{
    return t[3][x&255]^t[2][(x>>8)&255]^t[1][(x>>16)&255]^t[0][x>>24];
}
static inline uint32_t wcrc_update(const struct wcrc_tables *s,uint32_t prior,
                                   const uint8_t *p,uint32_t n,int eight)
{
    uint32_t x=~prior;
    while(n && ((uintptr_t)p&3)){
        x=(x>>8)^s->t[0][(x^*p++)&255];
        n--;
    }
    if(eight) while(n>=8){
        x=wcrc_four(s->t+4,x^wcrc_word(p))^wcrc_four(s->t,wcrc_word(p+4));
        p+=8;
        n-=8;
    }
    while(n>=4){
        x=wcrc_four(s->t,x^wcrc_word(p));
        p+=4;
        n-=4;
    }
    while(n--) x=(x>>8)^s->t[0][(x^*p++)&255];
    return ~x;
}
#endif
