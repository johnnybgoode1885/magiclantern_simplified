#include "platform/preview_aids.h"
#define LCD_TEST(c) do { if (!(c)) return __LINE__; } while (0)
static int lcd_modes_test(uint8_t *src)
{
    static aid_tile t;
    for (int i=0;i<506*1856;i+=4)
    {
        src[i]=128; src[i+1]=16;
        src[i+2]=127; src[i+3]=236;
    }
    struct aid_spot s=aid_center(src,1856);
    LCD_TEST(s.y==126 && s.u==-128 && s.v==127);
    for (int mode=AID_PEAK;mode<=AID_RIGHT;mode++)
    {
        LCD_TEST(!aid_build(t,src,900,475,1856,mode,16,235,48));
        LCD_TEST(!aid_build(t,src,900,506,1800,mode,16,235,48));
        LCD_TEST(aid_build(t,src,900,506,1856,mode,16,235,48));
        if (mode==AID_VECTOR) LCD_TEST(t[0][21]==1 && t[26][48]==55);
        if (mode==AID_SPOT) LCD_TEST(t[25][46]==5 && t[28][49]==5);
    }
    LCD_TEST(!aid_build(t,src,900,506,1856,AID_ZEBRA,32,32,1));
    for (int i=0;i<506*1856;i+=4)
    {
        src[i]=127; src[i+1]=src[i+3]=i/1856<253?15:236; src[i+2]=128;
    }
    LCD_TEST(aid_build(t,src,900,506,1856,AID_VECTOR,16,235,48));
    LCD_TEST(t[53][74]==1 && t[0][21]==2);
    LCD_TEST(aid_build(t,src,900,506,1856,AID_ZEBRA,16,235,48));
    LCD_TEST(t[0][2]==11 && t[53][1]==8 && t[0][0]!=11);
    for (int x=0;x<900;x++) src[253*1856+2*x+1]=x<300?0:x<600?128:255;
    for (int mode=AID_ZOOM;mode<=AID_RIGHT;mode++)
    {
        LCD_TEST(aid_build(t,src,900,506,1856,mode,0,255,1));
        LCD_TEST(t[27][48]==(mode==AID_LEFT?38:mode==AID_RIGHT?79:58));
    }
    return 0;
}
#ifndef EMBEDDED_TEST
static uint8_t image[506*1856];
int main(void) {return lcd_modes_test(image);}
#endif
