#ifndef RECORD_OSD_H
#define RECORD_OSD_H
/* Only raw4k_task owns these rows. No redraw event or notification
 * worker may repaint a previous recorder message over the next one. */
static struct {
    char text[112];
    unsigned visible, aux, timed, y, width, height;
    uint32_t since, duration;
} rec_osd;

static void rec_clear_line(void)
{
    if (rec_osd.visible && bmp_vram() && !gui_menu_shown())
        rec_erase(40,rec_osd.y,rec_osd.width,rec_osd.height);
    rec_osd.visible=rec_osd.timed=0;
}

static void rec_aux(int active)
{
    if (rec_osd.aux && bmp_vram() && !gui_menu_shown())
        rec_erase(40,12,680,22);
    rec_osd.aux=active;
}

static void rec_clear(void)
{
    rec_aux(0);
    rec_clear_line();
}

static void rec_replace(int red, unsigned ms)
{
    rec_clear_line();
    if (!bmp_vram() || gui_menu_shown()) return;
    /* The live bar ends just before the scope at y=64. The result
     * sits below Scene watch. Never change the live font mid-take. */
    rec_osd.y=ms ? 412 : 36;
    rec_osd.height=ms ? 32 : 28;
    unsigned font=ms ? FONT_LARGE : FONT_MED_LARGE;
    if (!red && bmp_string_width(font,rec_osd.text)>664) font=FONT_MED;
    if (!red && bmp_string_width(font,rec_osd.text)>664) font=FONT_MONO_20;
    int n=bmp_strlen_clipped(font,rec_osd.text,664);
    if (n<=0 || (unsigned)n>=sizeof(rec_osd.text)) return;
    /* Omit optional trailing counters together, never half a number. */
    if (rec_osd.text[n])
    {
        int end=n;
        while (end && rec_osd.text[end]!=' ') end--;
        if (end) n=end;
    }
    rec_osd.text[n]=0;
    unsigned bg=(red || ms) ? COLOR_RED : COLOR_BLACK;
    rec_osd.width=red ? 680 : 16+bmp_string_width(font,rec_osd.text);
    bmp_fill(bg,40,rec_osd.y,rec_osd.width,rec_osd.height);
    bmp_printf(FONT(font,COLOR_WHITE,bg),48,rec_osd.y,"%s",rec_osd.text);
    rec_osd.visible=1;
    if (ms)
    {
        rec_osd.since=get_ms_clock();
        rec_osd.duration=ms;
        rec_osd.timed=1;
    }
}

#define REC_LINE(red,ms,...) do { \
    snprintf(rec_osd.text,sizeof(rec_osd.text),__VA_ARGS__); \
    rec_replace(red,ms); \
} while (0)

static int rec_expire(void)
{
    if (!rec_osd.timed) return 0;
    uint32_t elapsed=(uint32_t)(get_ms_clock()-rec_osd.since);
    if (elapsed<rec_osd.duration) return 0;
    if (!rec_erase_try(40,rec_osd.y,rec_osd.width,rec_osd.height,
                       elapsed-rec_osd.duration<500)) return 0;
    rec_osd.visible=rec_osd.timed=0;
    return 1;
}
#endif
