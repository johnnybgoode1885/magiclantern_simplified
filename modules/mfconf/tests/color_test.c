#include "platform/preview_aids.h"
#include "continuity.h"
static int color_test(uint8_t *src)
{
    static aid_tile t;
    struct continuity a={9,5200,-1,2,35,28,100,80},b=a;
    if (continuity_diff(a,b)) return 125;
    b.kelvin=5300;
    if (continuity_diff(a,b)!=REF_WB) return 126;
    a.wb=b.wb=0;
    if (continuity_diff(a,b)) return 127;
    b.wb=1; b.gm++; b.focal++; b.aperture++; b.tv++; b.iso++;
    if (continuity_diff(a,b)!=63) return 128;
    for (int i=0;i<506*1856;i+=4)
    {
        src[i]=128; src[i+1]=src[i+3]=128; src[i+2]=228;
    }
    struct aid_spot avg=aid_center(src,1856);
    struct aid_rgb c=aid_convert(avg.y,avg.u,avg.v);
    if (c.r!=255 || c.g!=81 || c.b!=128) return 129;
    /* a gray Live View picture has U = V = 128 */
    if (aid_chroma(128) || aid_chroma(0)!=-128 || aid_chroma(255)!=127) return 135;
    if (!aid_build(t,src,900,506,1856,AID_RGB_HIST,16,235,48) ||
        t[0][95]!=8 || t[18][30]!=6 || t[36][48]!=11 || t[0][0]!=2) return 130;
    if (!aid_build(t,src,900,506,1856,AID_RGB_ZEBRA,16,235,48) ||
        t[0][2]!=8 || t[0][0]!=58) return 131;
    if (aid_build(t,src,900,506,1856,AID_RGB_ZEBRA,235,235,48)) return 132;
    for (int i=AID_RGB_SPOT;i<=AID_NEUTRAL;i++)
        if (!aid_build(t,src,900,506,1856,i,16,235,48) || t[25][46]!=5) return 133;
    c=aid_convert(128,0,0);
    if (c.r!=128 || c.g!=128 || c.b!=128 || aid_rgb_warning(c,128)) return 134;
    return 0;
}
#ifndef EMBEDDED_TEST
static uint8_t sample[506*1856];
int main(void){return color_test(sample);}
#endif
