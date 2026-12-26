/* Exercise the real monitor callbacks with a synthetic LCD and property state. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BMPPITCH 960
#define NOT_RECORDING (!canon_rec && !raw_rec)
#define RECORDING (!NOT_RECORDING)
#define BMP_LOCK(draw) do { assert(!locked); locked=1; draw; locked=0; } while(0);
#define MENU_UPDATE_FUNC(fn) void fn(void)
#define MENU_SET_VALUE(...) snprintf(value,sizeof(value),__VA_ARGS__)
#define MENU_SET_RINFO(...) snprintf(note,sizeof(note),__VA_ARGS__)
#define IT_ALWAYS_ON 1
#define CHOICES(...) (const char *[]){__VA_ARGS__}
#define MENU_EOL {0}

struct menu_entry {
    const char *name,*help,*help2,**choices;
    int *priv,max,icon_type;
    void (*update)(void);
    struct menu_entry *children;
};
static char value[35],note[35];
static uint8_t source[506*1856], screen[480*BMPPITCH];
static struct vram_info { void *vram; int width,height,pitch; } frame={source,900,506,1856};
static struct {unsigned raw_iso,iso,job_state;} lens_info={96,800,0};
static int lv=1, lv_dispsize=1, normal=1, scopes=1, fps=25000;
static int video_mode_resolution, ml_shutdown_requested, hdmi_code, sensor_cleaning;
static int half,menu,busy,canon_rec,raw_rec,locked,ml_refresh_display_needed;
static int fail_alloc,allocs,rotate,change,missing,reads,blank;
static uint32_t clock_ms,clock_us,elapsed;
static uint32_t get_ms_clock(void) { return clock_ms; }
static uint32_t get_us_clock(void) { return locked ? clock_us+elapsed : clock_us; }
static int angle_normal(void) { return normal && lv; }
static int planned_fps(void) { return fps; }
static int can_draw(void) { return !menu; }
static int get_halfshutter_pressed(void) { return half; }
static int raw_busy(void) { return busy; }
static int (*angle_raw_busy)(void)=raw_busy;
static int zebra_should_run(void) { return scopes; }
static int get_config_var(const char *s) { assert(!strcmp(s,"5d4.scopes")); return scopes; }
static uint8_t *bmp_vram(void) { assert(locked); return blank ? NULL : screen; }
static struct vram_info *get_yuv422_vram(void)
{
    reads++;
    return missing ? NULL : &frame;
}
static void *get_lcd_422_buf(void)
{
    if (!locked && change) { lens_info.iso=1600; change=0; }
    return locked && rotate ? source+4 : source;
}
static void *allocate(size_t n) { allocs++; return fail_alloc ? NULL : malloc(n); }
#define malloc allocate
#include "../cine_ei_ui.h"
#undef malloc

static void poll_ms(unsigned dt) { clock_ms+=dt; ei_poll(); assert(!locked); }
static void check_blank(void)
{
    assert(!ei_visible);
    for (unsigned i=0;i<sizeof(screen);i++) assert(!screen[i]);
}

int main(void)
{
    assert(!ei_rating(0,9) && !ei_rating(32001,9) && !ei_rating(800,19));
    assert(ei_rating(800,0)==100 && ei_rating(800,9)==800 && ei_rating(800,12)==1600);
    assert(ei_rating(32000,18)==256000 && ei_rating(100,0)==13);
    for (unsigned i=0;i<=EI_MAX;i++)
    {
        if (i) assert(ei_scale(i)>ei_scale(i-1));
        for (unsigned c=0;c<256;c++)
        {
            unsigned out=ei_gain(c,ei_scale(i));
            assert(out<=255 && (i!=EI_ZERO || c==out));
            if (c) assert(out>=ei_gain(c-1,ei_scale(i)));
        }
    }
    assert(!ei_render(NULL,source,900,506,1856,800,9,1));
    ei_tile tmp;
    assert(!ei_render(tmp,NULL,900,506,1856,800,9,1));
    assert(!ei_render(tmp,source,899,506,1856,800,9,1));
    assert(!ei_render(tmp,source,900,475,1856,800,9,1));
    assert(!ei_render(tmp,source,900,506,1800,800,9,1));
    assert(!ei_render(tmp,source,900,506,1856,800,9,0));
    assert(!ei_render(tmp,source,900,506,1856,800,9,4));
    for (unsigned i=0;i<sizeof(source);i++) source[i]=(i&1) ? 180 : 128;
    const unsigned a=(EI_Y+EI_HEAD)*BMPPITCH+EI_X, b=a+EI_W+EI_GAP;
    poll_ms(1000); assert(!allocs && !reads);
    *ei_menu[0].priv=EI_COLOR;
    *ei_menu[0].children[0].priv=12;
    ei_menu[0].children[1].update();
    assert(!strcmp(value,"ISO 800 > EI 1600"));
    fail_alloc=1; poll_ms(10); assert(ei_no_memory && allocs==1 && !reads);
    fail_alloc=0; poll_ms(1999); assert(allocs==1);
    screen[a+1]=4;
    poll_ms(1); assert(allocs==2 && reads==1 && ei_visible && ml_refresh_display_needed);
    assert(screen[a+1]==4 && screen[a]>=80 && screen[b]>screen[a]);
    poll_ms(159); assert(reads==1);
    screen[a+2]=15; half=1; poll_ms(1);
    assert(!screen[a] && screen[a+1]==4 && screen[a+2]==15);
    screen[a+1]=screen[a+2]=0; half=0; check_blank();
    ei_mode=EI_WARN; poll_ms(160); assert(screen[b]==15 && screen[a]!=15);
    ei_step=EI_ZERO; poll_ms(160); assert(screen[b]==screen[a]);
    blank=1; poll_ms(160); blank=0; menu=1; poll_ms(1); check_blank(); menu=0;
    int *blocked[]={&busy,&half,&menu,&video_mode_resolution,&sensor_cleaning,&hdmi_code,
                    &ml_shutdown_requested,&canon_rec,&raw_rec,&missing,&rotate};
    for (unsigned i=0;i<sizeof(blocked)/sizeof(*blocked);i++)
    {
        poll_ms(160); assert(ei_visible);
        *blocked[i]=1; poll_ms(160); check_blank(); *blocked[i]=0;
    }
    assert(!ei_no_memory);
    clock_us=UINT32_MAX-1000; elapsed=40000; poll_ms(160); check_blank();
    elapsed=39999; poll_ms(160); assert(ei_visible);
    change=1; poll_ms(160); check_blank(); lens_info.iso=800;
    lens_info.raw_iso=0; poll_ms(160); check_blank();
    ei_status(); assert(!strcmp(value,"Fixed ISO required")); lens_info.raw_iso=96;
    lens_info.job_state=1; poll_ms(160); check_blank(); lens_info.job_state=0;
    scopes=0; poll_ms(160); check_blank(); ei_status(); assert(!strcmp(note,"Global Draw off")); scopes=1;
    fps=50000; poll_ms(160); check_blank(); fps=25000;
    lv_dispsize=5; poll_ms(160); check_blank(); lv_dispsize=1;
    normal=0; poll_ms(160); check_blank(); normal=1;
    angle_raw_busy=NULL; ei_mode=EI_MONO;
    clock_ms=UINT32_MAX-100; poll_ms(1); assert(ei_visible);
    poll_ms(160); assert(ei_visible);
    lv=0; poll_ms(1); check_blank(); assert(!ei_layer); lv=1;
    poll_ms(160); assert(ei_visible);
    ei_mode=0; poll_ms(1); check_blank(); assert(!ei_layer);
    for (unsigned i=0;i<sizeof(source);i++) assert(source[i]==((i&1) ? 180 : 128));
    printf("PASS Cine EI menu, paired display, gain, clipping, ownership, failures and idle gates (%u bytes)\n",
        (unsigned)sizeof(struct ei_overlay));
    return 0;
}
