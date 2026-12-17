#include "take_review.h"
extern bool get_halfshutter_pressed(void);
extern int display_is_on(void);
static struct review_strip *strip;
static int cache_lj, review_mode, review_percent;
static unsigned review_count,review_first,review_header,review_tick,review_pos;
static uint64_t review_guid;
static char review_name[64];
static int review_drawn,review_hold,review_thumb;
static unsigned review_at;
static volatile int browse_request;
static review_tile review_image;
#include "lj_play_ui.h"
static void play_free(void)
{
    if (play_image) { fio_free(play_image); play_image=NULL; }
}

static void review_reset(void)
{
    play_free();
    if (review_drawn) { review_drawn=0; redraw(); }
    memset(&play_index,0,sizeof play_index);
    play_w=play_h=play_offset=play_bggr=0;
    review_at=review_hold=review_thumb=browse_request=0;
    review_mode=review_count=review_pos=0;
    if (strip) { fio_free(strip); strip=NULL; }
}

/* This reader only accepts the fixed layout of our plain FHD writer.
 * Validate identity and all offsets before allocating a frame buffer. */
static int review_read(unsigned n)
{
    uint32_t size;
    uint64_t offset=review_header+(uint64_t)n*FHD_STRIDE;
    if (n>=review_count || FIO_GetFileSize(review_name,&size) ||
        offset+FHD_STRIDE>size) return 0;
    FILE *file=FIO_OpenFile(review_name,O_RDONLY);
    if (!file) return 0;
    mlv_file_hdr_t h;
    mlv_vidf_hdr_t v;
    int ok=FIO_ReadFile(file,&h,sizeof(h))==sizeof(h) &&
        !memcmp(h.fileMagic,"MLVI",4) && h.blockSize==sizeof(h) && h.fileGuid==review_guid &&
        h.videoClass==1 && h.videoFrameCount==review_count &&
        FIO_SeekSkipFile(file,offset,SEEK_SET)==(int64_t)offset &&
        FIO_ReadFile(file,&v,sizeof(v))==sizeof(v) &&
        !memcmp(v.blockType,"VIDF",4) && v.frameNumber==review_first+n &&
        v.blockSize==FHD_STRIDE && v.frameSpace==FHD_SLOT_PAD-sizeof(v) &&
        FIO_SeekSkipFile(file,offset+FHD_SLOT_PAD,SEEK_SET)==(int64_t)(offset+FHD_SLOT_PAD);
    uint16_t *buf=ok ? fio_malloc(FHD_BYTES) : NULL;
    ok=buf && FIO_ReadFile(file,buf,FHD_BYTES)==FHD_BYTES;
    FIO_CloseFile(file);
    if (ok)
        for (unsigned y=0;y<RV_H;y++)
            for (unsigned x=0;x<RV_W;x++)
            {
                unsigned row=((2*y+1)*FHD_HEIGHT/(2*RV_H))&~1u;
                unsigned col=((2*x+1)*FHD_WIDTH/(2*RV_W))|1;
                review_image[y][x]=review_ink(buf[row*FHD_WIDTH+col],4088);
            }
    if (buf) fio_free(buf);
    return ok;
}

static int review_ready(void)
{
    return !session_active && !ml_rec_request && !RECORDING && lv && movie_is_fhd25() &&
           !hdmi_code && display_is_on() && !gui_menu_shown() &&
           gui_state==GUISTATE_IDLE && !get_halfshutter_pressed();
}
#include "lj_browser.h"
static void review_poll(void)
{
    if (!review_mode || !review_ready())
    {
        play_free();
        if (review_drawn) { review_drawn=0; redraw(); }
        if (!review_mode || ml_rec_request || RECORDING || !lv || !movie_is_fhd25() ||
            hdmi_code || !display_is_on() || get_halfshutter_pressed())
        {
            review_pos=review_mode=review_hold=review_thumb=0;
        }
        return;
    }
    unsigned now=get_ms_clock();
    unsigned delay=play_rate==1 ? 1000 : play_rate==2 ? 500 : play_rate==3 ? 0 : 200;
    if (review_mode==2 && now-review_tick<delay) return;
    review_tick=now;
    unsigned count=review_count;
    if (strip) for (count=0;review_find(strip,count)>=0;count++) {}
    if (!count)
    {
        review_mode=0;
        NotifyBox(2500,"No FHD frames to review");
        return;
    }
    if (review_mode==2) review_thumb=review_hold=0;
    unsigned n=review_mode==1 ? (review_hold ? review_at :
        (unsigned)((uint64_t)(count-1)*review_percent/100)) : review_pos%count;
    if (n>=count) n=count-1;
    if (review_mode==1 && review_drawn && review_pos==n) return;
    unsigned frame=review_first+n;
    if (strip)
    {
        int i=review_find(strip,n);
        if (i<0) return;
        memcpy(review_image,strip->tiles[i],sizeof(review_image));
        frame=strip->frame[i]-review_first;
    }
    else if (!(play_w ? play_read(n) : review_read(n)))
    {
        play_free();
        review_mode=0;
        if (review_ready()) NotifyBox(2500,"MLV read failed");
        return;
    }
    if (play_w && !strip) frame=play_frame;
    if (!review_ready() || !review_mode) return;
    BMP_LOCK(
        uint8_t *dst=bmp_vram();
        if (dst && review_ready())
        {
            if (play_w && !strip && review_thumb)
            {
                for (unsigned y=0;y<play_rows/2;y++)
                    for (unsigned x=0;x<180;x++)
                        bmp_putpixel_fast(dst,20+x,176+y,play_image[2*y*PLAY_W+2*x]);
                bmp_printf(FONT_SMALL,215,180,"%s",review_name);
                bmp_printf(FONT_SMALL,215,204,"%ux%u  %u bit  25p",play_w,play_h,play_depth);
                bmp_printf(FONT_SMALL,215,228,"%u frames  %u chunks",count,play_chunks);
            }
            else if (play_w && !strip)
            {
                int top=240-play_rows;
                bmp_printf(FONT_SMALL,20,top-21,"LJ92 %s  %u/%u  frame %u      ",play_render_color?"Color":"Green",n+1,count,frame);
                for (unsigned y=0;y<2*play_rows;y++)
                    for (unsigned x=0;x<720;x++)
                        bmp_putpixel_fast(dst,x,top+y,play_image[(y/2)*PLAY_W+x/2]);
            }
            else
            {
                bmp_printf(FONT_SMALL,230,146,"%s  frame %u      ",strip?"LJ cache":"MLV 16",frame);
                for (int y=0;y<135;y++)
                    for (int x=0;x<240;x++)
                        bmp_putpixel_fast(dst,230+x,168+y,review_image[y/5][x/5]);
            }
            review_drawn=1;
        }
    )
    review_at=n;
    unsigned step=play_w && !strip && play_stride>=1 && play_stride<=3 ? 1u<<play_stride : 1;
    review_pos=review_mode==1 ? n : (step>=count-n ? 0 : n+step);
    ml_refresh_display_needed=1;
}
