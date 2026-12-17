#ifndef RECORD_ERASE_H
#define RECORD_ERASE_H
/* In the non-zebra path the 5D4 core skips transparent pixels. Retire
 * only pixels still matching the recorder's indexed layer. Never wipe
 * Canon's whole shared surface. Layout from vram.h (DIGIC 6 MARV). */
#ifndef REC_ERASE_TEST
extern struct semaphore *winsys_sem;
extern uint32_t indexed2rgb(uint8_t color);
extern struct rec_surface {
    uint32_t signature;
    uint32_t *bitmap;
    void *opacity;
    uint32_t flags,width,height;
} *rgb_vram_info;
#endif
static int rec_erase_try(unsigned x,unsigned y,unsigned w,unsigned h,int retry)
{
    if (x>=720 || y>=480 || !w || !h || w>720-x || h>480-y) return 0;
    uint8_t *idx=bmp_vram();
    if (!idx || gui_menu_shown()) return 0;
    static uint32_t palette[80];
    if (!palette[1])
        for (unsigned i=0;i<80;i++) palette[i]=indexed2rgb(i);
    struct semaphore *sem=winsys_sem;
    int locked=!hdmi_code && sem && take_semaphore(sem,10)==0;
    /* During idle expiry retain the source until the display lock is
     * available. An indexed clear alone loses the pixels to compare. */
    if (!locked && retry && !hdmi_code) return 0;
    if (locked)
    {
        struct rec_surface *s=rgb_vram_info;
        int valid=s && s->bitmap && s->width==960 && s->height==540 && !hdmi_code;
        if (!valid && retry)
        {
            give_semaphore(sem);
            return 0;
        }
        if (valid)
        {
            for (unsigned row=y;row<y+h;row++)
            {
                uint8_t *src=idx+row*960+x;
                uint32_t *dst=s->bitmap+(row+30)*960+120+x;
                for (unsigned i=0;i<w;i++)
                {
                    unsigned c=src[i];
                    if (c && c<80 && dst[i]==palette[c]) dst[i]=0;
                }
            }
        }
    }
    bmp_fill(COLOR_EMPTY,x,y,w,h);
    if (locked) give_semaphore(sem);
    return 1;
}

static void rec_erase(unsigned x,unsigned y,unsigned w,unsigned h)
{
    rec_erase_try(x,y,w,h,0);
}
#ifdef FULL_SCOPE_H
/* Clear only the previous dot/stripe lattice, including the RGB copy
 * when it still matches. Leave other ML marks and Canon graphics intact. */
static int rec_unmark(unsigned w,unsigned h,int mode,int retry)
{
    if (mode==METER_FULL_PEAK) return rec_erase_try(0,64,720,400,retry);
    uint8_t *idx=bmp_vram();
    if (!idx || !w || w>720 || !h || h>400 || hdmi_code || gui_menu_shown()) return 0;
    struct semaphore *sem=winsys_sem;
    int locked=sem && !take_semaphore(sem,10);
    struct rec_surface *s=locked ? rgb_vram_info : 0;
    uint32_t *rgb=s && s->width==960 && s->height==540 ? s->bitmap : 0;
    if (rgb || !retry)
    {
        unsigned start=(64+(400-h)/2)*960+(720-w)/2;
        uint32_t colors[16];
        for (unsigned i=0;i<16;i++) colors[i]=indexed2rgb(i);
        for (unsigned y=0;y<h;y++)
        {
            int zebra=mode==METER_FULL_ZEBRA;
            if (!zebra && (y&2)) continue;
            for (unsigned j=0;j<2;j++)
            for (unsigned x=zebra ? ((j-y)&7) : j;x<w;x+=8)
            {
                unsigned pos=start+y*960+x,c=idx[pos];
                if (zebra ? c!=8 : (c!=5 && c!=6 && c!=11 && c!=14 && c!=15)) continue;
                unsigned off=pos+30*960+120;
                if (rgb && rgb[off]==colors[c]) rgb[off]=0;
                idx[pos]=0;
            }
        }
    }
    if (locked) give_semaphore(sem);
    return rgb || !retry;
}
#endif
#endif
