/* Host-only 12/14-bit SOF3 reference using a recorded Canon FHD header.
 * Two interleaved components, left predictor, unmodified DC tables. */
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
static unsigned code[2][15], length[2][15], acc, used;
static void emit(unsigned v, unsigned n)
{
    acc = (acc << n) | (v & ((1u<<n)-1));
    used += n;
    while (used >= 8)
    {
        used -= 8;
        unsigned b = (acc >> used) & 255;
        putchar(b);
        if (b == 255) putchar(0);
    }
}
int main(int argc,char **argv)
{
    assert(argc==4 || argc==5);
    int w=atoi(argv[2]),h=atoi(argv[3]);
    int depth = argc==5 ? atoi(argv[4]) : ((w==2496 || w==2464) ? 14 : 12);
    assert(depth==12 || depth==14);
    int wide = w==6720 && (h==480 || h==2160 || h==1260 || h==1496 || h==3780 || h==4480);
    assert((depth==14 && (wide || (w==3360 && h==1890) || (w==2240 && h==1260) ||
                          (w==2248 && h==1265) || (w==4096 && h==2160) ||
                          ((w==2496 || w==2464) && h==2616))) ||
           (w==4104 && h==2166) || (w==4960 && h==2616));
    uint8_t hdr[98];
    FILE *f=fopen(argv[1],"rb");
    assert(f && !fseek(f,4444,SEEK_SET) && fread(hdr,1,98,f)==98);
    fclose(f);
    assert(!memcmp(hdr,"\xff\xd8\xff\xc4\x00\x42",6));
    assert(!memcmp(hdr+70,"\xff\xc3\x00\x0e\x0e",5));
    assert(!memcmp(hdr+80,"\x01\x11\0\x02\x11\0\xff\xda\0\x0a\x02\x01\0\x02\x10\x01\0\0",18));
    for(int c=0;c<2;c++)
    {
        uint8_t *table=hdr+6+32*c;
        assert(*table==c);
        int j=0;
        unsigned bits=0;
        for(int n=1;n<=16;n++,bits<<=1)
            for(int k=0;k<table[n];k++)
            {
                assert(j<15 && bits<(1u<<n));
                int v=table[17+j++];
                assert(v<15 && !length[c][v]);
                code[c][v]=bits++;
                length[c][v]=n;
            }
        assert(j==15);
    }
    hdr[74]=depth;
    hdr[75]=h>>8; hdr[76]=h;
    hdr[77]=w>>9; hdr[78]=w>>1;
    fwrite(hdr,1,sizeof(hdr),stdout);
    int above[2]={1<<(depth-1),1<<(depth-1)};
    for(int y=0;y<h;y++)
    {
        int prev[2]={above[0],above[1]};
        uint32_t pending=0;
        int available=0;
        for(int x=0;x<w;x++)
        {
            if(available<depth)
            {
                int lo=getchar(),hi=getchar();
                assert(lo>=0 && hi>=0);
                pending=(pending<<16)|(hi<<8)|lo;
                available+=16;
            }
            available-=depth;
            int sample=(pending>>available)&((1u<<depth)-1);
            int c=x%2, d=sample-prev[c];
            prev[c]=sample;
            if(x<2)above[c]=sample;
            int n=0;
            for(int m=abs(d);m;m>>=1)n++;
            emit(code[c][n],length[c][n]);
            emit(d<0 ? d-1 : d,n);
        }
        assert(!available);
    }
    if(used)emit(255,8-used);
    putchar(255);putchar(217);
    assert(getchar()==EOF && !fflush(stdout));
}

