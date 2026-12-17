#include "../photo_grid.h"
#include "../match.h"
#define PHOTO_CHECK(x) do { if (!(x)) return __LINE__; } while (0)
static int photo_test(uint8_t *buf)
{
    for (int i=0; i<960*480; i++) buf[i]=0;
    struct photo_grid g={0};
    buf[4*960+240]=7;
    for (int m=1; m<=3; m++)
    {
        PHOTO_CHECK(grid_paint(&g,buf,960,m,5));
        PHOTO_CHECK(!grid_paint(&g,buf,960,m,5));
        int count=0;
        for (int k=0; k<960*480; k++)
            if (buf[k]==5) { PHOTO_CHECK(k%960<720); count++; }
        PHOTO_CHECK(count==(m==1?299:m==2?300:41));
    }
    buf[240*960+360]=8;
    PHOTO_CHECK(grid_paint(&g,buf,960,0,5));
    PHOTO_CHECK(buf[240*960+360]==8 && buf[4*960+240]==7);
    PHOTO_CHECK(!grid_paint(&g,buf,719,1,5) && !grid_paint(&g,buf,960,9,5));
    PHOTO_CHECK(settings_ev8(112,40,72)==88);
    PHOTO_CHECK(settings_ev8(104,48,72)==88);
    PHOTO_CHECK(settings_ev8(120,40,80)==88);
    PHOTO_CHECK(!match_iso(71) && !match_iso(140));
    for (int iso=72; iso<=139; iso++)
    {
        int a=match_iso(iso);
        PHOTO_CHECK(a>=iso-1 && a<=iso+1);
        PHOTO_CHECK(a%8==0 || a%8==3 || a%8==5);
    }
    struct speed_plan p=speed_for(104,72,128,112);
    PHOTO_CHECK(p.tv==128 && p.iso==96 && !p.over);
    PHOTO_CHECK(speed_for(104,80,128,96).over);
    PHOTO_CHECK(speed_for(104,120,144,136).over);
    return 0;
}
#ifndef EMBEDDED_TEST
static uint8_t lcd[960*480];
int main(void){return photo_test(lcd);}
#endif
