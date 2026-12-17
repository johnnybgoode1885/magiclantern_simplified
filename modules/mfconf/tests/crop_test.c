#include "../crop_guide.h"
static int crop_test(uint8_t *buf)
{
    static struct crop_layer layer;
    const unsigned size=768*480;
    for (unsigned i=0;i<size;i++) buf[i]=i%768>=720 ? 101 : 0;
    if (crop_key(1,2,1,1,0) || crop_key(0,0,0,0,1)) return 101;
    for (unsigned mode=1;mode<=3;mode++)
    for (unsigned scenario=0;scenario<3;scenario++)
    {
        unsigned key=crop_key(mode,mode,scenario!=0,scenario==2 ? 3 : 0,0);
        if (!crop_paint(&layer,buf,768,key,5,1,15)) return 102;
        if (crop_paint(&layer,buf,768,key,5,1,15)) return 103;
        unsigned first=0,n=0,title=0;
        for (unsigned i=0;i<size;i++)
        {
            if (buf[i]==5) { first=i; n++; }
            if (buf[i]==15) title++;
        }
        if (n<200 || (!!title)!=(mode==1 && scenario!=0)) return 104;
        buf[first]=8;
        if (!crop_paint(&layer,buf,768,key|16,5,1,15) || buf[first]!=8) return 105;
        if (!crop_paint(&layer,buf,768,0,5,1,15) || buf[first]!=8) return 106;
        buf[first]=0;
        for (unsigned i=0;i<size;i++) if (buf[i]!=(i%768>=720 ? 101 : 0)) return 107;
    }
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void){static uint8_t buf[768*480];return crop_test(buf);}
#endif
