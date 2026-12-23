/* qemu-arm layout regression for the custom font build, no physical devices. */
#include <stdint.h>
#include "../selector.h"
#define BMP_W_MINUS -120
#define BMP_H_MINUS -30
#define BMP_TOTAL_WIDTH 960
#define BMP_TOTAL_HEIGHT 540
#define COLOR_GRAY(n) (38+(n)*41/100)
#define COLOR_ORANGE 19
#define COLOR_WHITE 1
#define COLOR_BLACK 2
static int files_ready;
static unsigned char pixels[540*960];
static unsigned char *bmp_vram(void) { return pixels+30*960+120; }
static void bmp_putpixel_fast(unsigned char *vram,int x,int y,unsigned char c)
{
    if ((unsigned)x>=720 || (unsigned)y>=480 || c>=80) __builtin_trap();
    vram[x+y*960]=c;
}
static void bmp_fill(int c,int x,int y,int w,int h)
{
    if (x< -120 || y< -30 || x+w>840 || y+h>510 || c>=80) __builtin_trap();
    for (int j=y;j<y+h;j++)
        for (int i=x;i<x+w;i++) bmp_vram()[j*960+i]=c;
}
#include "../panel.h"
void _start(void)
{
    for (int i=0;i<9;i++)
    {
        files_ready=i!=6;
        usb_panel_paint(i<6?i:1,i==7,i==8);
        unsigned pos=0;
        while (pos<sizeof(pixels))
        {
            register int fd asm("r0")=1;
            register void *ptr asm("r1")=pixels+pos;
            register unsigned n asm("r2")=sizeof(pixels)-pos;
            register int op asm("r7")=4;
            asm volatile("svc 0" : "+r"(fd) : "r"(ptr),"r"(n),"r"(op) : "memory");
            if (fd<=0) __builtin_trap();
            pos+=fd;
        }
    }
    register int zero asm("r0")=0, exit_op asm("r7")=1;
    asm volatile("svc 0" : : "r"(zero),"r"(exit_op) : "memory");
    __builtin_unreachable();
}
