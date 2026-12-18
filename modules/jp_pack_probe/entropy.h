/* Benchmark full entropy bytes only. Canon predictor 1, interleaved channels.
 * 8 x 4096 samples, at most 25 bits/sample plus stuffing < 256 KiB. */
static unsigned entropy8(const uint16_t *src,uint8_t *dst,const uint8_t *dht){
    unsigned len[15]={0},code[15]={0},idx=16,next=0;
    for(unsigned n=1;n<=16;n++){
        for(unsigned i=0;i<dht[n-1];i++){
            if(idx>=31||n>11||dht[idx]>14||len[dht[idx]])return 0;
            unsigned k=dht[idx++];
            len[k]=n;code[k]=next++<<k;
        }
        next<<=1;
    }
    if(idx!=31)return 0;
    unsigned above[]={8192,8192},used=0,bits=0,pos=0;
    for(unsigned y=0;y<8;y++){
        unsigned prev[]={above[0],above[1]};
        above[0]=src[0]>>2;above[1]=src[1]>>2;
        for(unsigned x=0;x<4096;x++){
            unsigned p=*src++>>2;
            int delta=(int)p-(int)prev[x&1];
            prev[x&1]=p;
            unsigned mag=delta<0?-delta:delta;
            unsigned k=mag?32-__builtin_clz(mag):0;
            unsigned value=code[k]|((delta-(delta<0))&((1u<<k)-1));
            unsigned size=k+len[k];
            bits=(bits<<size)|value;
            used+=size;
            while(used>=8){
                used-=8;
                unsigned b=(bits>>used)&255;
                dst[pos++]=b;
                if(b==255)dst[pos++]=0;
            }
        }
    }
    return pos;
}
