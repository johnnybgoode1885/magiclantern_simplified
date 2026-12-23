/* Host-only LCD layout test. Run at ML root after building the module. */
#include <stdio.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <assert.h>
#include <stdlib.h>
#include <png.h>
#include "../selector.h"
#define BMP_W_MINUS -120
#define BMP_H_MINUS -30
#define BMP_TOTAL_WIDTH 960
#define BMP_TOTAL_HEIGHT 540
#define COLOR_GRAY(n) (38 + (n)*41/100)
#define COLOR_ORANGE 19
#define COLOR_WHITE 1
#define COLOR_BLACK 2
#define FONT_LARGE 0x40201
#define FONT_MED 0x20201
#define FONT(size,fg,bg) (((size)&0xffff0000) | (fg) | ((bg)<<8))
static int files_ready=1;
static const char *const usb_labels[]={"PTP","Files","RAW video","Webcam", "File storage", "Camera FS"};
static unsigned char *bmp_vram(void);
static unsigned char screen[480][720][3];
static void bmp_fill(int c,int x,int y,int w,int h)
{
    static const unsigned char gray[] = {9,18,27,36,41,46,50,55,59,64,69,73,82,92,101,110,117,119,124,129,133,138,142,147,152,156,161,165,170,175,179,184,188,193,198,202,207,211,216,221,225,230};
    assert(c==1 || c==2 || c==19 || (c>=38 && c<=79));
    unsigned char v=c==1?235:c<38?0:gray[c-38];
    for (int j=y;j<y+h;j++) for(int i=x;i<x+w;i++)
        if ((unsigned)j<480 && (unsigned)i<720) {
            unsigned char *p=screen[j][i];
            p[0]=c==19?231:v; p[1]=c==19?109:v; p[2]=c==19?0:v;
        }
}
static unsigned char *bmp_vram(void) {return &screen[0][0][0];}
static void bmp_putpixel_fast(unsigned char *vram, int x, int y, unsigned char c)
{
    assert(vram==bmp_vram() && x>=0 && x<720 && y>=0 && y<480);
    bmp_fill(c,x,y,1,1);
}
static void bmp_printf(int f,int x,int y,const char *fmt,...)
{
    char s[128]; va_list ap;
    va_start(ap,fmt);
    int n=vsnprintf(s,sizeof(s),fmt,ap);
    va_end(ap);
    assert(n>0 && n<(int)sizeof(s));
    unsigned char buf[65536];
    FILE *fp=fopen(f>>16==4?"data/fonts/argnor32.rbf":"data/fonts/argnor23.rbf","rb");
    assert(fp);
    int bytes=fread(buf,1,sizeof(buf),fp);
    fclose(fp);
    int hdr[9]; memcpy(hdr,buf+72,sizeof(hdr));
    int pitch=hdr[0]/hdr[2];
    for(int i=0;i<n;i++) {
        int idx=s[i]-hdr[4];
        assert(idx>=0 && s[i]<=hdr[5] && hdr[8]+(idx+1)*hdr[0]<=bytes);
        int width=buf[hdr[7]+idx];
        assert(x+width<=720 && y+hdr[2]<=480);
        bmp_fill((f>>8)&255,x,y,width,hdr[2]);
        for(int row=0;row<hdr[2];row++) for(int col=0;col<width;col++)
            if(buf[hdr[8]+idx*hdr[0]+row*pitch+col/8]&(1<<(col%8)))
                bmp_fill(f&255,x+col,y+row,1,1);
        x+=width;
    }
}
#include "../panel.h"
int main(int argc,char **argv)
{
    assert(argc==3);
    int mode=atoi(argv[1]);
    assert(mode>=0 && mode<=8);
    files_ready=mode!=6;
    usb_panel_paint(mode>5?1:mode,mode==7,mode==8);
    png_image image={.version=PNG_IMAGE_VERSION,.width=720,.height=480,.format=PNG_FORMAT_RGB};
    return !png_image_write_to_file(&image,argv[2],0,screen,0,NULL);
}
