/* Exercise the real menu and callback code with synthetic camera events. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define USB_PANEL_FIXTURE
#define MODULE_KEY_PORTABLE 1
struct event { int type, param; void *obj; int arg; };
static int module_translate_key(int key,int target) {assert(target==1); return key;}
static int lv, gui_state, busy, unavailable, ml_refresh_display_needed;
struct semaphore {int held;} sem;
static struct semaphore *winsys_sem=&sem;
static int take_semaphore(struct semaphore *s,int t)
{
    assert(!s->held && t>0);
    if(busy) return 1;
    s->held=1;
    return 0;
}
static void give_semaphore(struct semaphore *s) { assert(s->held); s->held=0; }
static unsigned char indexed[960*540], rgba[960*540*4];
static unsigned char *usb_surface(void) {return unavailable?NULL:rgba;}
static unsigned char *bmp_vram(void) {return indexed+30*960+120;}
#define fio_malloc malloc
#define fio_free free
#define CONFIG_INT(name, var, init) int var = init
#define MENU_SELECT_FUNC(name) void name(int delta)
#define MENU_UPDATE_FUNC(name) void name(void)
#define MENU_SET_VALUE(fmt, ...) ((void)0)
struct menu_entry {
    int *priv, min, max;
    char *name;
    void (*select)(int);
    void (*update)(void);
    char *help, *help2;
};
enum { MODULE_KEY_WHEEL_LEFT=1, MODULE_KEY_WHEEL_RIGHT, MODULE_KEY_WHEEL_UP,
       MODULE_KEY_WHEEL_DOWN, MODULE_KEY_PRESS_SET, MODULE_KEY_PRESS_HALFSHUTTER,
       MODULE_KEY_MENU, MODULE_KEY_PLAY, MODULE_KEY_TRASH, MODULE_KEY_UNPRESS_SET,
       MODULE_KEY_PRESS_LEFT, MODULE_KEY_PRESS_UP, MODULE_KEY_PRESS_RIGHT,
       MODULE_KEY_PRESS_DOWN, MODULE_KEY_REC, MODULE_KEY_INFO };
#define BMP_W_MINUS -120
#define BMP_H_MINUS -30
#define BMP_TOTAL_WIDTH 960
#define BMP_TOTAL_HEIGHT 540
#define BMP_LOCK(x) do {x} while (0);
#define COLOR_GRAY(n) (38 + (n)*41/100)
#define COLOR_ORANGE 19
#define COLOR_WHITE 1
#define COLOR_BLACK 2
#define FONT_LARGE 0x40001
#define FONT_MED 0x20001
#define FONT(size,fg,bg) ((size) | (fg) | ((bg)<<8))
#ifndef USB_PANEL_CLASSIC
#include "../build/usb_masks.h"
#endif
static unsigned ml_shutdown_requested, paints, rows, lit, texts;
static int lcd_dark;
static int display_is_on(void) {return !lcd_dark;}

static void bmp_fill(int col,int x,int y,int w,int h)
{
    assert(x>=-120 && y>=-30 && x+w<=840 && y+h<=510);
    if (w==960) {paints++; rows=lit=texts=0;}
    if (w==676 && h==50) {rows++; lit+=col==COLOR_ORANGE;}
    if (w==656 && h==54) {rows++; lit+=col==COLOR_ORANGE;}
}
#ifdef USB_RASTER_MENU
static unsigned char raster[480][720];

static void bmp_putpixel_fast(unsigned char *base, int x, int y, unsigned char shade)
{
    assert(base==bmp_vram() && x>=0 && x<720 && y>=0 && y<480);
    assert(shade==1 || (shade>=38 && shade<80));
    raster[y][x]=shade;
    texts++;
}
#else
static void bmp_printf(int font,int x,int y,const char *fmt,...)
{
    assert(font && x>=0 && x<720 && y>=0 && y<480 && fmt);
    texts++;
}
#endif
static int rawusb_stopping, RECORDING, raw_probe_running, rawprobe_running;
static int module_update_in_progress, usb_transition_active, files_ready = 1;
static unsigned now, usb_first_paint_ms, cable, released, shown;
static unsigned cli(void) { return 0; }
static void sei(unsigned irq) { assert(!irq); }
static int usb_cable_in(void) { return cable; }
static int gui_menu_shown(void) { return 0; }
static unsigned get_ms_clock(void) { return now; }
static void usb_files_release(void) { released++; }
static void usb_files_forget(void) {}

static void NotifyBox(int ms, const char *msg, ...) { assert(ms && msg); shown++; }
static int usb_disconnect_pending, usb_scratch_size, streaming;
static int usb_stream_active(void) { return streaming; }
static void usb_stream_release(void) { streaming = 0; }
static void usb_scratch_release(void) { usb_scratch_size = 0; }
static int mirroring;
static int usb_mirror_active(void) { return mirroring; }
static void usb_mirror_close(void) { mirroring = 0; }
enum { GUIMODE_PLAY = 1 };
static int sensor_cleaning, mode;
static int get_gui_mode(void) { return mode; }
static int mode_stuck;
static void SetGUIRequestMode(int m) { assert(m != mode); if (!mode_stuck) mode=m; }
static int disk_start(void) {return 1;}
#include "../ui.h"
static void replug(void)
{
    cable=0; now+=1000; usb_poll_ui();
    assert(!popup.connected && usb_service==USB_PTP);
    cable=1; now+=1000;
}
static void ask(int mode, int remember)
{
    replug();
    usb_poll_ui(); now+=750; usb_poll_ui(); now+=250; usb_poll_ui();
    assert(popup.visible && usb_painted && !popup.remember);
    popup.cursor=mode;
    if (remember) assert(!usb_key(MODULE_KEY_INFO) && popup.remember);
    assert(popup.visible && usb_chooser);
    assert(!usb_key(MODULE_KEY_PRESS_SET) && !usb_key(MODULE_KEY_UNPRESS_SET));
    assert(!popup.visible);
}
/* LCD off at idle, then a disk picked, then a replug while playback closes. */
static void playback(void)
{
    lv=gui_state=mode=RECORDING=ml_shutdown_requested=sensor_cleaning=0;
    unavailable=busy=usb_scratch_size=mirroring=streaming=rawusb_stopping=0;
    usb_disconnect_pending=usb_transaction=usb_play_attempted=0;
    disk_state=DISK_OFF; usb_chooser=files_ready=1;
    lcd_dark=1;
    replug();
    usb_poll_ui(); now+=750; usb_poll_ui();
    assert(popup.visible && usb_painted && !mode); /* drawn in the dark */
    now+=20; usb_poll_ui();
    assert(mode==GUIMODE_PLAY);
    unsigned before=paints;
    now+=20; usb_poll_ui(); assert(paints==before); /* still dark */
    lcd_dark=0;
    for (int i=0; i<5; i++) { now+=20; usb_poll_ui(); }
    assert(paints==before+5);
    now+=1500; usb_poll_ui(); before=paints;
    now+=20; usb_poll_ui(); assert(paints==before); /* back to 300 ms */
    popup.cursor=USB_RAMDISK;
    assert(!usb_key(MODULE_KEY_PRESS_SET) && !usb_key(MODULE_KEY_UNPRESS_SET));
    assert(disk_state==DISK_PENDING);
    mode_stuck=1;
    usb_poll_ui(); now+=100; usb_poll_ui();
    assert(!usb_painted && usb_play_attempted==2 && disk_state==DISK_PENDING); /* playback still has the card */
    mode_stuck=mode=0;
    usb_poll_ui(); usb_poll_ui();
    assert(!usb_play_attempted && disk_state==DISK_RUNNING);
    disk_state=DISK_OFF; usb_service=USB_PTP;

    ask(USB_PTP,0);
    now+=300; mode_stuck=1; usb_poll_ui();
    assert(usb_play_attempted==2);
    cable=0; now+=20; usb_poll_ui(); cable=1; now+=20; usb_poll_ui();
    now+=750; usb_poll_ui();
    assert(popup.visible && usb_play_attempted==2 && !usb_painted);
    mode_stuck=mode=0;
    now+=20; usb_poll_ui(); assert(usb_painted && !usb_play_attempted);
    now+=150; usb_poll_ui(); assert(mode==GUIMODE_PLAY && usb_play_attempted==1);
    puts("list before playback, dark LCD, disk waits for playback, replug while closing passed");
}

/* INFO marks the box, SET stores the mode, Prefs brings the list back. */
static void test_remember(void)
{
    lv=gui_state=mode=RECORDING=0;
    usb_chooser=1; usb_default=USB_PTP;
    ask(USB_FILES,0);
    assert(usb_chooser && usb_default==USB_PTP && usb_service==USB_FILES);
    /* INFO twice clears the box. Nothing is stored before SET. */
    ask(USB_PTP,0);
    replug();
    usb_poll_ui(); now+=750; usb_poll_ui(); now+=250; usb_poll_ui();
    assert(!usb_key(MODULE_KEY_INFO) && popup.remember && usb_chooser);
    assert(!usb_key(MODULE_KEY_INFO) && !popup.remember);
    assert(!usb_key(MODULE_KEY_INFO));
    replug(); /* unplugged with the box marked but no SET */
    assert(usb_chooser);
    for (int m=USB_PTP; m<USB_RAMDISK; m++)
    {
        usb_chooser=1;
        ask(m,1);
        assert(!usb_chooser && usb_default==m && usb_service==m);
        usb_last_service=USB_WEBCAM; /* a host tool changed mode since */
        for (int n=0;n<3;n++)
        {
            replug();
            unsigned before=paints;
            usb_poll_ui();
            assert(usb_service==m && !usb_waiting());
            now+=5000; usb_poll_ui();
            assert(usb_service==m && paints==before && !mode);
        }
    }
    /* A recording at plug-in delays an ordinary mode, never loses it. */
    usb_default=USB_FILES;
    replug();
    RECORDING=1; usb_poll_ui(); now+=5000; usb_poll_ui();
    assert(usb_service==USB_PTP && popup.pending);
    RECORDING=0; usb_poll_ui();
    assert(usb_service==USB_FILES && !popup.pending);
    /* A host control that takes PTP first is not overridden. */
    replug();
    RECORDING=1; usb_poll_ui(); RECORDING=0;
    assert(usb_enter()); usb_claim_ptp(); usb_files_leave();
    usb_poll_ui();
    assert(usb_service==USB_PTP && !usb_waiting());
    /* Remembered card sharing starts once, and an eject stays ejected. */
    usb_chooser=1;
    ask(USB_RAMDISK,1);
    assert(!usb_chooser && usb_default==USB_RAMDISK && disk_state==DISK_PENDING);
    now+=300; usb_poll_ui(); usb_poll_ui(); usb_poll_ui();
    assert(disk_state==DISK_RUNNING);
    disk_state=DISK_DONE; usb_poll_ui();
    for (int n=0;n<20;n++) { now+=1000; usb_poll_ui(); }
    assert(!disk_state && usb_service==USB_PTP && !usb_waiting());
    replug();
    usb_poll_ui(); now+=2999; usb_poll_ui();
    assert(!disk_state && popup.pending);
    now++; usb_poll_ui();
    assert(disk_state==DISK_PENDING && usb_service==USB_RAMDISK);
    disk_state=DISK_DONE; usb_poll_ui();
    /* Not shared later if Live View or a recording was on at plug-in. */
    for (int n=0;n<2;n++)
    {
        replug();
        unsigned notes=shown;
        lv=!n; RECORDING=n;
        usb_poll_ui(); now+=4000; usb_poll_ui();
        lv=RECORDING=0;
        now+=9000; usb_poll_ui();
        assert(!disk_state && usb_service==USB_PTP && !usb_waiting() && shown==notes+1);
    }
    /* Prefs turns the question on again with the box clear, and off again
     * for the service in use. */
    usb_prefs[1].select(1);
    assert(usb_chooser);
    ask(USB_DATA,0);
    assert(usb_chooser);
    usb_prefs[1].select(1);
    assert(!usb_chooser && usb_default==USB_DATA);
    usb_prefs[1].update();
    replug(); usb_poll_ui();
    assert(usb_service==USB_DATA);
    puts("INFO box, remembered modes, eject, refusal and Prefs passed");
}
int main(void)
{
    memset(indexed,0x37,sizeof(indexed));
    memset(rgba,0x68,sizeof(rgba));
    cable = 1;
    usb_last_service = USB_FILES;
    assert(usb_chooser);
    assert(usb_enter());
    usb_claim_ptp();
    usb_files_leave();
    assert(popup.connected && !usb_waiting());
    popup = (struct usb_selector){0};
    usb_chooser = 0;
    usb_poll_ui();
    now = 900;
    usb_poll_ui();
    assert(popup.connected && !usb_waiting() && !paints && usb_service == USB_PTP);
    assert(usb_last_service == USB_FILES && !usb_writes);
    assert(usb_choose(USB_DATA, 0));
    usb_poll_ui();
    assert(usb_service == USB_DATA);
    cable = 0;
    usb_poll_ui();
    assert(released == 1);
    released = 0;
    cable = usb_chooser = 1;
    usb_last_service = USB_FILES;
    now = 0;
    usb_poll_ui();
    assert(!shown);
    now = 749;
    usb_poll_ui();
    assert(!paints && !mode && popup.pending && !popup.visible);
    now = 750;
    usb_poll_ui();
    /* The list comes first, then playback opens under it. */
    assert(paints==1 && !mode && usb_first_paint_ms==750 && usb_service==USB_PTP);
    now = 899;
    usb_poll_ui();
    assert(paints==1 && !mode);
    now = 900;
    usb_poll_ui();
    assert(paints==1 && mode==GUIMODE_PLAY);
    now = 950;
    usb_poll_ui();
    assert(paints==2 && mode==GUIMODE_PLAY);
    now = 1000;
    usb_poll_ui();
    assert(paints==3 && !shown && popup.cursor == USB_FILES);
    assert(rows==6 && lit==1);
#ifdef USB_RASTER_MENU
    for (int mode=0; mode<USB_MODES; mode++)
    {
        usb_panel_paint(mode,0,mode&1);
        assert(rows==6 && lit==1 && texts>5000);
    }
    usb_panel_paint(1,1,0);
    unsigned seen[80]={0}, levels=0;
    for (int y=0;y<80;y++)
        for (int x=0;x<720;x++)
            seen[raster[y][x]]=1;
    for (int i=38;i<80;i++) levels+=seen[i];
    assert(levels>=12);
    puts("CUD menu coverage, pixel bounds, six rows and selection passed");
#else
    assert(texts==20);
#endif
    assert(!usb_files_enter(5) && usb_waiting());
    struct event e={.param=3,.arg=4};
    assert(!usb_raw_event(&e) && popup.cursor==USB_DATA && usb_wheel_events==1);
    assert(usb_service==USB_PTP);
    memset(indexed,0,sizeof(indexed));
    memset(rgba,0,sizeof(rgba));
    assert(!usb_key(MODULE_KEY_PRESS_SET) && usb_service == USB_DATA);
    assert(!usb_key(MODULE_KEY_UNPRESS_SET));
    busy=1;
    usb_poll_ui();
    assert(usb_saved && !usb_restores);
    busy=0;
    usb_poll_ui();
    assert(mode==GUIMODE_PLAY && !usb_painted); /* let playback finish opening */
    now = 1150;
    usb_poll_ui();
    assert(!mode && usb_restores==1 && !usb_saved && !usb_waiting());
    for(unsigned i=0;i<sizeof(indexed);i++) assert(indexed[i]==0x37);
    for(unsigned i=0;i<sizeof(rgba);i++) assert(rgba[i]==0x68);
    puts("Grouped wheel single step, busy retry and both display layers restored");
    assert(!usb_files_enter(0));
    streaming = 1;
    assert(!usb_choose(USB_WEBCAM, 0));
    streaming = 0;
    assert(usb_choose(USB_WEBCAM, 0));
    assert(usb_choose(USB_DATA, 0));
    usb_prefs[0].select(-1);
    assert(usb_service == USB_FILES);
    assert(!usb_files_enter(0x11));
    usb_prefs[2].select(1);
    assert(usb_files_enter(5) == 2);
    usb_files_leave();
    assert(!usb_files_enter(5) && !usb_files_enter(7));
    assert(!usb_choose(USB_PTP, 0));
    assert(usb_files_enter(6));
    usb_files_leave();
    assert(!usb_writes && !usb_mounted);
    assert(usb_files_enter(7) == 1);
    usb_files_leave();
    assert(!usb_files_enter(5) && !usb_files_enter(7) && !usb_choose(USB_DATA, 0));
    assert(usb_files_enter(6));
    usb_files_leave();
    assert(usb_enter() && !usb_choose(USB_PTP, 0));
    usb_files_leave();
    RECORDING = 1;
    assert(!usb_choose(USB_DATA, 0) && !usb_files_enter(1));
    RECORDING = 0;
    usb_prefs[2].select(1);
    assert(usb_files_enter(5) == 2);
    cable = 0;
    usb_poll_ui();
    assert(!released);
    usb_files_leave();
    usb_poll_ui();
    assert(usb_service==USB_PTP && !usb_writes && !usb_mounted && released == 1);
    mode=GUIMODE_PLAY; /* pre-existing playback */
    cable = 1;
    usb_poll_ui();
    now += 800;
    usb_poll_ui();
    assert(popup.visible && popup.cursor == USB_FILES);
    assert(usb_first_paint_ms == 750);
    now += 3600000;
    usb_poll_ui();
    assert(popup.visible && usb_key(0));
    assert(!usb_key(MODULE_KEY_MENU) && !usb_key(MODULE_KEY_PLAY));
    assert(!usb_key(MODULE_KEY_PRESS_HALFSHUTTER) && !usb_key(MODULE_KEY_REC));
    assert(!usb_key(MODULE_KEY_TRASH) && popup.visible);
    files_ready = 0;
    assert(!usb_key(MODULE_KEY_PRESS_SET) && popup.visible && popup.error);
    files_ready = 1;
    assert(!usb_key(MODULE_KEY_PRESS_UP) && popup.cursor==USB_PTP);
    assert(!usb_key(MODULE_KEY_PRESS_DOWN) && popup.cursor==USB_FILES);
    assert(!usb_key(MODULE_KEY_WHEEL_RIGHT) && popup.cursor==USB_DATA);
    RECORDING = 1;
    usb_poll_ui();
    assert(!popup.visible && popup.pending && usb_key(MODULE_KEY_REC));
    RECORDING = 0;
    usb_poll_ui();
    assert(popup.visible && popup.cursor==USB_DATA && usb_service==USB_PTP);
    assert(usb_enter());
    assert(!usb_key(MODULE_KEY_PRESS_SET) && popup.visible && popup.error);
    usb_files_leave();
    cable=0;
    usb_poll_ui();
    assert(!usb_waiting() && usb_key(MODULE_KEY_MENU));
    assert(mode==GUIMODE_PLAY);
    mode=0;
    cable=1;
    mirroring = 1;
    assert(!usb_choose(USB_DATA, 0));
    usb_scratch_size = 17;
    usb_disconnect_pending = 1;
    assert(!usb_files_enter(5));
    usb_poll_ui();
    assert(popup.pending && !usb_disconnect_pending && !usb_scratch_size && !mirroring);
    unavailable=1;
    now+=900;
    usb_poll_ui();
    now+=250;
    usb_poll_ui();
    assert(!mode && !usb_painted && !usb_saved && !usb_waiting() && usb_save_failures==1);
    assert(!usb_choose(USB_RAMDISK,0));
    unavailable=0; cable=0;
    usb_poll_ui();
    cable=1; usb_poll_ui(); now+=900; usb_poll_ui(); now+=300; usb_poll_ui();
    assert(usb_painted && usb_service==USB_PTP);
    popup.cursor=USB_RAMDISK;
    assert(!usb_key(MODULE_KEY_PRESS_SET) && disk_state==DISK_PENDING);
    assert(!usb_enter() && !usb_files_enter(5));
    now+=300; usb_poll_ui(); usb_poll_ui(); usb_poll_ui();
    assert(disk_state==DISK_RUNNING && !usb_painted);
    assert(!usb_key(MODULE_KEY_PRESS_SET) && !disk_stop);
    disk_state=DISK_DONE;
    usb_poll_ui();
    assert(usb_service==USB_PTP && !disk_state && !disk_stop);
    assert(popup.pending && !popup.visible && popup.cursor==USB_RAMDISK);
    assert(usb_enter());usb_files_leave();
    now+=750;usb_poll_ui();now+=250;usb_poll_ui();
    assert(popup.visible && usb_painted && usb_service==USB_PTP && !disk_state);
    now+=60000;usb_poll_ui();
    assert(popup.visible && usb_service==USB_PTP && !disk_state);
    assert(!usb_key(MODULE_KEY_WHEEL_DOWN) && popup.cursor==USB_CAMERA_FS);
    assert(!usb_key(MODULE_KEY_WHEEL_DOWN) && popup.cursor==USB_PTP);
    assert(!usb_key(MODULE_KEY_PRESS_SET));usb_poll_ui();
    assert(!usb_waiting() && !usb_painted && usb_service==USB_PTP);
    disk_state=DISK_DONE;cable=0;usb_poll_ui();
    assert(!usb_waiting() && !disk_state);
    puts("eject reopens selector, PTP remains active, no auto-export, unplug clean");
    test_remember();
    playback();
    puts("boot, reconnect, mode, lease and disconnect guards passed");
}
