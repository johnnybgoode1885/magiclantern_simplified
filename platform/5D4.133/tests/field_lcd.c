#include "platform/preview_aids.h"
#define INSET_CHECK(c) do { if (!(c)) return __LINE__; } while (0)
static int inset_test(uint8_t *image)
{
    static aid_tile t;
    for (int i=0;i<506*1856;i++) image[i]=128;
    for (int mode=AID_133;mode<=AID_200;mode++)
    {
        INSET_CHECK(aid_build(t,image,900,506,1856,mode,16,235,48));
        int rows=0;
        for (int i=0;i<54;i++) if (t[i][42]==58) rows++;
        INSET_CHECK(rows==(mode==AID_133?41:mode==AID_150?36:mode==AID_180?30:27));
    }
    image[226*1856+2*404+1]=255;
    INSET_CHECK(aid_build(t,image,900,506,1856,AID_COMBO,16,235,48));
    INSET_CHECK(t[0][2]==8 && t[0][1]==6 && t[0][4]==58);
    INSET_CHECK(!aid_build(t,image,900,475,1856,AID_COMBO,16,235,48));
    INSET_CHECK(!aid_build(t,image,900,506,1856,AID_COMBO,200,150,48));
    INSET_CHECK(!aid_build(t,image,900,506,1856,AID_LAST+1,16,235,48));
    return 0;
}
#ifndef EMBEDDED_TEST
static uint8_t src[506*1856];
int main(void){return inset_test(src);}
#endif
