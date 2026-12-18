/* Compare code lengths for synthetic two-component predictor-1 residuals.
 * Excludes JPEG markers, byte stuffing, alignment and MLV overhead. */
#include <stdio.h>
#include <string.h>
#include "../fhd_lj_huffman.h"
static unsigned cost(const uint32_t *table, const unsigned *hist)
{
    const unsigned char *t=(const unsigned char *)table;
    unsigned sum=0, k=16;
    for (unsigned b=1;b<=16;b++)
        for (unsigned j=0;j<t[b-1];j++)
        {
            unsigned cat=t[k++];
            sum+=hist[cat]*(b+cat);
        }
    return sum;
}
int main(void)
{
    const char *patterns[]={"black","flat","gradient","clip","checker","noise","dark_noise","exposure"};
    for (unsigned p=0;p<8;p++)
    for (int bits=14;bits>=10;bits-=2)
    {
        unsigned hist[15]={0}, seed=17;
        int above[2]={1<<(bits-1),1<<(bits-1)};
        for (int y=0;y<128;y++)
        {
            int prev[2]={above[0],above[1]};
            for (int x=0;x<256;x++)
            {
                seed=1664525u*seed+1013904223u;
                int v[]={2048,8192,64*x,x<128?2048:16383,((x/2+y)&1)*16383,
                         (int)(seed>>18),2048+(int)(seed>>22)-512,y<64?2048:15000};
                int pixel=v[p]>>(14-bits), d=pixel-prev[x&1];
                if (x<2) above[x]=pixel;
                prev[x&1]=pixel;
                unsigned category=0;
                for (int a=d<0?-d:d; a; a>>=1) category++;
                hist[category]++;
            }
        }
        const uint32_t *alt=bits==14?lj_fit14:bits==12?lj_navy12:lj_navy10;
        printf("%s %d %u %u\n",patterns[p],bits,bits==10?0:cost(lj_canon,hist),cost(alt,hist));
    }
}
