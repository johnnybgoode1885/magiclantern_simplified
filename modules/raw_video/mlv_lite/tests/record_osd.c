#include <stdint.h>
#define FONT_MED 12
#define FONT_MED_LARGE 14
#define FONT_LARGE 16
#define FONT_MONO_20 10
#define FONT_SMALL 8
#define COLOR_EMPTY 0
#define COLOR_RED 8
#define COLOR_BLACK 2
#define COLOR_WHITE 1
#define FONT(font,fg,bg) (font)
static unsigned char image[480][720];
static int menu,absent;
static uint32_t now;
#define get_ms_clock() now
#define gui_menu_shown() menu
#define bmp_vram() (absent ? (void*)0 : (void*)image)
static int bmp_string_width(int font,const char *s){int w=0;while(*s++)w+=font;return w;}
static int bmp_strlen_clipped(int font,const char *s,int width){int n=0;while(s[n] && (n+1)*font<=width)n++;return n;}
static void bmp_fill(int color,int x,int y,int w,int h){
    for(int j=y;j<y+h;j++)for(int i=x;i<x+w;i++)image[j][i]=color;
}
static void bmp_printf(int font,int x,int y,const char*fmt,const char *s){
    bmp_fill(1,x,y,bmp_string_width(font,s),font==12?23:12);
}
static void copy(char *d,unsigned n,const char *s){
    while(*s && --n)*d++=*s++;
    *d=0;
}
#define snprintf copy
static int blocked;
static int rec_erase_try(unsigned x,unsigned y,unsigned w,unsigned h,int retry){
    if (blocked && retry) return 0;
    bmp_fill(0,x,y,w,h);return 1;
}
#define rec_erase(x,y,w,h) bmp_fill(0,x,y,w,h)
#include "../record_osd.h"
#define CHECK(x) do{if(!(x))return __LINE__;}while(0)
int main(void){
    image[64][40]=7;image[40][39]=9;
    now=UINT32_MAX-100;
    REC_LINE(0,5000,"Long result with a lot of text to replace");
    CHECK(image[425][400] && !image[40][40] && image[443][40]==8 && !image[444][40]);
    REC_LINE(1,0,"REC");
    CHECK(image[40][40] && !image[425][400] && !rec_osd.timed);
    now=5000;rec_expire();CHECK(image[40][40]);
    rec_aux(1);image[16][300]=8;rec_aux(0);CHECK(!image[16][300]);
    now=UINT32_MAX-100;
    REC_LINE(0,5000,"Saved");
    now+=4999;rec_expire();CHECK(image[414][40] && !image[40][40]);
    blocked=1;now++;CHECK(!rec_expire() && image[414][40] && rec_osd.timed);
    now+=40;blocked=0;CHECK(rec_expire() && !image[414][40] && !rec_expire());
    REC_LINE(0,3000,"Result");blocked=1;
    now+=3499;CHECK(!rec_expire() && image[414][40]);
    now++;CHECK(rec_expire() && !image[414][40]);blocked=0;
    REC_LINE(1,0,"012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789");
    CHECK(image[36][40]==8 && image[44][719]==8 && image[63][719]==8 && image[64][40]==7);
    rec_clear();CHECK(!image[44][719] && image[64][40]==7 && image[40][39]==9);
    menu=1;REC_LINE(0,0,"hidden");CHECK(!image[40][40]);
    menu=0;absent=1;REC_LINE(0,0,"no bitmap");CHECK(!rec_osd.visible);
    return 0;
}
#ifdef __arm__
void _start(void){int rc=main();asm volatile("mov r0,%0;mov r7,#1;svc 0"::"r"(rc):"r0","r7");}
#endif
