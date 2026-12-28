#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "config.h"
#include "propvalues.h"
#include "zebra.h"
#include "lens.h"
#include "mem.h"
#include "fio-ml.h"
#include "timer.h"
#include "tasks.h"
#include "debug.h"
#define RD(addr) (*(volatile uint32_t *)(addr))
#define WR(addr,v) (*(volatile uint32_t *)(addr)=(v))
#include "matrix.h"
#include "lucky.h"
#include "presets.h"
#include "panel.h"
#include "notify_box.h"

extern int display_is_on(void);
#define DARK_CATALOG
#include "dark_settings.h"
void darkroom_add(const char *labels[][STOCKS]);
void darkroom_stop(void);
static CONFIG_INT("film.engine", family, 0);
static CONFIG_INT("film.stock", stock, 0);
static CONFIG_INT("film.recipe", recipe, 0);
static CONFIG_INT("film.process", process, 0);
static CONFIG_INT("film.lut", lut_pick, 0);
static CONFIG_INT("film.strength", amount, 4);
static CONFIG_INT("film.warmth",warmth,0);
static CONFIG_INT("film.saturation",saturation,0);
static CONFIG_INT("film.contrast",contrast,0);
static CONFIG_INT("film.halation",halation,0);
static CONFIG_INT("film.expired_years",expired,0);
static CONFIG_INT("film.haze",haze,0);
static CONFIG_INT("film.haze_for2",haze_for,-1);
static CONFIG_INT("film.grain",grain,0);
static CONFIG_INT("film.halo_jpeg",halo_jpeg,0);
static CONFIG_INT("film.grain_jpeg",grain_jpeg,0);
static CONFIG_INT("film.motion",motion_kind,0);
static CONFIG_INT("film.motion_wear",motion_wear,3);
/* Stock the sliders were last set for. */
static CONFIG_INT("film.preset3",preset,-1);
static CONFIG_INT("film.lcd_only",lcd_only,0);
static int enabled, monochrome, loaded=-1, last_recipe=-1;
static unsigned char sony[729][3];
static struct lut custom;
#include "keys.h"

static volatile int bypass,stop,running;
static volatile unsigned set_events,dial_events,steps;
static volatile int load_request;
static void load_cube(int index);
#include "preview.h"
static void burn_lights_out(int hold);
#define FILES_HOLD(on) burn_lights_out(on)
#include "files.h"
#include "burn_movie.h"
#include "halo_lcd.h"
/* Atomic access and fast clamping need the camera's own instruction set. */
#ifdef __arm__
#pragma GCC push_options
#pragma GCC target("arch=armv7-r")
#endif
#include "photo_hook.h"
#ifdef __arm__
#pragma GCC pop_options
#endif
#include "wb.h"

/* Each engine has its own stocks and remembers the last one. The lists have
 * equal length, padded with "", so a half-updated menu entry stays valid. */
enum { ENGINES=4, LONGEST=STOCKS>SONY?STOCKS:SONY };
static const char *names[ENGINES][LONGEST];
static struct { int *pick,count; } engines[ENGINES]={
    {&stock,STOCKS},{&recipe,SONY},{&lut_pick,LUTS+4},{&process,PROCESSES}
};
static void fill_names(void) {
    static const char *const cubes[]={"LOOK1.CUBE","LOOK2.CUBE","LOOK3.CUBE","LOOK4.CUBE"};
    for(int e=0;e<ENGINES;e++) for(int i=0;i<LONGEST;i++) names[e][i]="";
    for(int i=0;i<STOCKS;i++) names[0][i]=stocks[i].name;
    for(int i=0;i<SONY;i++) names[1][i]=recipes[i].name;
    for(int i=0;i<LUTS;i++) names[2][i]=film_luts[i].name;
    for(int i=0;i<4;i++) names[2][LUTS+i]=cubes[i];
    for(int i=0;i<PROCESSES;i++) names[3][i]=processes[i].name;
}
static struct menu_entry items[];
static void show_engine(void);
static MENU_UPDATE_FUNC(engine_update) { show_engine(); }
static MENU_UPDATE_FUNC(wb_update) {
    if(wb_camera) return;
    int i=current(),kelvin=i<STOCKS?stocks[i].kelvin:0;
    if(kelvin) MENU_SET_VALUE("Film, %dK",kelvin);
    else MENU_SET_VALUE("Film, none");
    if(wb_failed) MENU_SET_WARNING(MENU_WARN_ADVICE,"The camera did not accept the white balance.");
}
static MENU_UPDATE_FUNC(expired_update) {
    if(expired) MENU_SET_VALUE("%d year%s",expired,expired==1?"":"s");
    else MENU_SET_VALUE("OFF");
}
static MENU_UPDATE_FUNC(haze_update) {
    if(haze) MENU_SET_VALUE("%d.%d%%",haze/2,haze%2*5);
    else MENU_SET_VALUE("OFF");
}
static MENU_UPDATE_FUNC(grain_update) {
    if(grain>0) MENU_SET_VALUE("%d, %s",grain,grain<7?"fine":grain<15?"medium":"coarse");
    else MENU_SET_VALUE("OFF");
}
static MENU_UPDATE_FUNC(motion_update) {
#ifdef BURN_TRACE
    unsigned n=burn_trace.n?burn_trace.n:1;
    if(motion_kind==BURN_VHS) MENU_SET_VALUE("%u %u %u L%u U%u F%u S%u",burn_last.drawn,burn_last.late,burn_last.missed,burn_slid.lines/n,burn_slid.us/n,burn_slid.failed,burn_slid.skipped/n);
    else MENU_SET_VALUE("%u %u %u %u %u %u %u %u %u %u",burn_last.drawn,burn_last.late,burn_last.missed,burn_trace.paint/n,burn_trace.moved,burn_trace.coded,burn_trace.shown,burn_trace.stray,burn_trace.lit,burn_trace.fresh);
#endif
    if(!motion_kind) return;
    if(burn_last.fast) MENU_SET_WARNING(MENU_WARN_ADVICE,"Last movie was 50p or faster: nothing drawn.");
    else if(burn_last.drawn) MENU_SET_HELP("Last movie: %u frames, %u late, %u missed.",burn_last.drawn,burn_last.late,burn_last.missed);
}
static MENU_UPDATE_FUNC(summary) {
    MENU_SET_VALUE("%s",status);
    MENU_SET_HELP("SET %u, dial %u, steps %u. Apply %u, restore %u.",set_events,dial_events,steps,changes,restored);
}

static struct menu_entry items[]={{
    .name="Film simulation",.priv=&enabled,.max=1,
    .choices=CHOICES("OFF","ON"),
    .help="SET + dial or joystick L/R. Tap SET for original.",
    .children=(struct menu_entry[]){
        {.name="Apply to",.priv=&lcd_only,.max=1,.choices=CHOICES("Photos and video","LCD only"),
         .help="Photos and video: JPEG, Canon movies and Live View.",
         .help2="Not CR2 or ML RAW. Choose the look before recording."},
        {.name="Engine",.priv=&family,.max=ENGINES-1,.update=engine_update,
         .choices=CHOICES("M-Film","Sony inspired","Custom LUT","Color process"),
         .help="Each engine has its own stocks."},
        {.name="Stock",.priv=&stock,.max=STOCKS-1,.choices=names[0],.update=engine_update,
         .help="Sets Warmth, Saturation, Contrast, Halation and WB.",
         .help2="Does not change ISO. LOOKn.CUBE loads from ML/LUTS."},
        {.name="White balance",.priv=&wb_camera,.max=1,.choices=CHOICES("Film","Camera"),.update=wb_update,
         .help="Film: set the Kelvin the stock is made for (M-Film).",
         .help2="Change it by hand any time. OFF brings your WB back."},
        {.name="Strength",.priv=&amount,.max=4,.choices=CHOICES("0%","25%","50%","75%","100%")},
        {.name="Warmth",.priv=&warmth,.min=-5,.max=5,.help="Starts at the stock's own warmth."},
        {.name="Saturation",.priv=&saturation,.min=-5,.max=5,.help="Starts at the stock's own saturation."},
        {.name="Contrast",.priv=&contrast,.min=-5,.max=5,.help="Starts at the stock's own contrast."},
        {.name="Expired",.priv=&expired,.max=EXPIRED_MAX,.update=expired_update,.icon_type=IT_PERCENT_OFF,
         .help="Haze and color shift of old film. Each stock ages its own way.",
         .help2="Years past the date on the box. Adds Haze and Grain."},
        {.name="Haze",.priv=&haze,.max=HAZE_MAX,.update=haze_update,.icon_type=IT_PERCENT_OFF,
         .help="Milky veil over the picture. Grows with Expired.",
         .help2="Change it by hand any time. Not shown with LCD only."},
        {.name="Halation",.priv=&halation,.max=3,.choices=CHOICES("OFF","Low","Medium","High"),
         .help="Highlight glow. Pick a stock to reset its strength.",
         .help2="LCD preview in idle FHD 25p with Global Draw off."},
        {.name="Halation in JPEGs",.priv=&halo_jpeg,.max=1,.choices=CHOICES("OFF","ON"),
         .help="Bake highlight glow into JPEG photos before grain.",
         .help2="Photos and video only. Skips split buffers. Slower saving."},
        {.name="Grain",.priv=&grain,.max=GRAIN_MAX,.update=grain_update,.icon_type=IT_PERCENT_OFF,
         .help="Set by the stock and its age. Preview on the LCD only.",
         .help2="Idle FHD 25p, Global Draw off. For photos: next item, or grain.py."},
        {.name="Grain in JPEGs",.priv=&grain_jpeg,.max=1,.choices=CHOICES("OFF","ON"),
         .help="Adds the grain to JPEG photos. Not to RAW or movies.",
         .help2="Each photo takes about 3 s longer to save."},
        {.name="Motion",.priv=&motion_kind,.max=4,.choices=CHOICES("OFF","8 mm film","16 mm film","35 mm film","VHS tape"),.update=motion_update,
         .help="Dust, scratches or tape faults, in Canon 1080p movies up to 30p.",
         .help2="Also shown in Live View. Not in 4K, ML RAW or photos."},
        {.name="Wear",.priv=&motion_wear,.max=10,.icon_type=IT_PERCENT_OFF,
         .help="Dirt and faults for Motion. 0 is clean, 10 is worn out."},
        {.name="Monochrome",.priv=&monochrome,.max=1,.choices=CHOICES("OFF","ON"),
         .help="Black and white. SET + dial returns to looks."},
        {.name="Status",.update=summary,.icon_type=IT_ALWAYS_ON},MENU_EOL,
    }
}};
enum { STOCK_ITEM=2 };
static void show_engine(void) {
    struct menu_entry *e=items[0].children+STOCK_ITEM;
    int f=(unsigned)family<ENGINES?family:0;
    e->choices=names[f];
    e->max=engines[f].count-1;
    e->priv=engines[f].pick;
}
/* Read a custom LUT once when it is picked. */
static void auto_load(void) {
    static int tried=-1;
    int slot=card_slot();
    if(!enabled || current()!=BUILTINS || (unsigned)slot>3) {tried=-1;return;}
    if(loaded==slot || tried==slot || load_request) return;
    custom_note="Loading LUT";
    tried=slot;load_request=1+slot;
}

void dark_copy(struct dark_settings *s)
{
    int e=limit(family,0,ENGINES-1);
    *s=(struct dark_settings){
        .engine=e,.index=limit(*engines[e].pick,0,engines[e].count-1),
        .film_wb=!wb_camera,.amount=limit(amount,0,4),
        .warmth=step_limit(warmth),.saturation=step_limit(saturation),
        .contrast=step_limit(contrast),.years=limit(expired,0,EXPIRED_MAX),
        .haze=limit(haze,0,HAZE_MAX),.halo=limit(halation,0,3),
        .grain=limit(grain,0,GRAIN_MAX),.mono=!!monochrome
    };
}

/* The caller owns the returned grid. Darkroom never borrows the live LUT. */
int dark_cube(int index,struct lut *lut) {
    char path[]="ML/LUTS/LOOK1.CUBE";
    path[12]+=index;
    uint32_t size=0;
    if(RECORDING || FIO_GetFileSize(path,&size) || !size || size>1536*1024) {
        return -1;
    }
    char *data=fio_malloc(size+1);
    unsigned char (*dst)[3]=malloc(MAX_SAMPLES*3);
    int n=0;
    if(data && dst && read_file(path,data,size)==size) {
        data[size]=0;
        if(strlen(data)==size) n=parse_cube(data,dst);
    }
    if(data) fio_free(data);
    if(!n) {
        if(dst) free(dst);
        return 0;
    }
    *lut=(struct lut){n,dst};
    return 1;
}

static void load_cube(int index) {
    loaded=-1;
    struct lut lut;
    int ok=dark_cube(index,&lut);
    if(ok!=1) {
        status=custom_note=ok<0?"No file / too large":"Load failed";
        return;
    }
    if(custom.rgb) free((void *)custom.rgb);
    custom=lut;
    loaded=index;
    status="LUT loaded";
}

static unsigned keys(unsigned opaque) {
    const struct event *event=(const struct event *)(uintptr_t)opaque;
    if(!event) return 1;
    unsigned param=event->param;
    unsigned key=shortcut_key(param);
    if(!key) return 1;
    static struct shortcut s;
    int ready=lcd_only?shortcut_allowed(&s):files_keys();
    if(ready && param==4) set_events++;
    if(ready && param<4) dial_events++;
    enum action a=action_for(&s,key,ready,get_ms_clock());
    if(a==PASS) return 1;
    if(a==COMPARE) bypass=!bypass;
    if(a==NEXT || a==PREV) {
        steps++;monochrome=0;
        int f=(unsigned)family<ENGINES?family:0;
        *engines[f].pick=advance(*engines[f].pick,a==NEXT?1:-1,engines[f].count);
        bypass=0;
    }
    return 0;
}
static void worker(void *unused){
    unsigned started=get_ms_clock();
    while(!stop && !ml_shutdown_requested){
        struct lut lut;const char *name;
        pick(&lut,&name);
        auto_load();
        /* Never both: the LCD look must be gone before the files get theirs. */
        if((lcd_only && !(files && files->base)) || applied>=0 || restore_state!=IDLE) poll();
        else files_poll(enabled && !lcd_only);
        halo_update();
        int photos=enabled && !lcd_only && !bypass;
        if(!photo_effects(photos && grain_jpeg?grain:0,monochrome||own.gray,
                          photos && halo_jpeg?halation:0)) {
            grain_jpeg=halo_jpeg=0;NotifyBox(2000,"JPEG effects unavailable");
        }
        /* Let the camera settle first. Then undo a film WB left from before. */
        if((unsigned)get_ms_clock()-started>=WB_START_MS) {
            int i=current();
            wb_poll(enabled && !lcd_only && !bypass && !wb_camera && i<STOCKS?stocks[i].kelvin:0,i);
        }
        msleep(enabled || applied>=0 ? 10:100);
    }
    /* On unload there will be no next worker poll. Drain a pending reset
     * only while the panel is accessible, with a bounded wait. */
    for(int n=0;applied>=0 && n<UNLOAD_MS/10+2;n++) {
        hide();
        if(applied<0 || restore_state!=VERIFYING) break;
        msleep(10);
    }
    /* Stock color for the files too, once a recording or photo is done. */
    enabled=0;
    for(int n=0;files && !ml_shutdown_requested && n<UNLOAD_MS/10;n++) {files_poll(0);if(files) msleep(10);}
    if(files) {free(files);files=NULL;}
    for(int n=0;wb_set && !ml_shutdown_requested && n<UNLOAD_MS/10;n++) {wb_poll(0,-1);if(wb_set) msleep(10);}
    for(int n=0;halo && halo->visible && n<10;n++) {
        halo_submit(0);
        if(halo->visible) msleep(10);
    }
    if(halo) {free(halo);halo=NULL;}
    while(photo_at[0] || photo_at[1] || photo_work) {photo_remove();if(photo_work) msleep(10);}
    running=0;
}
/* Both Darkroom and Live View use the same immutable grids after startup.
 * FIO needs DMA-safe storage. Load before registering menus or workers. */
film_grid film_card[70];
static int load_grids(void)
{
    const char *path = "ML/data/FILM.LUT";
    uint32_t size;
    if (FIO_GetFileSize(path, &size) || size != sizeof(film_card))
        return 0;
    void *buf = fio_malloc(size);
    if (!buf) return 0;
    int ok = read_file(path, buf, size) == size;
    if (ok) memcpy(film_card, buf, size);
    free(buf);
    return ok;
}

static unsigned start_module(void) {
    if(!is_camera("5D4","1.3.3")) return 1;
    if (!load_grids()) {
        NotifyBox(4000, "Filmlook: check ML/data/FILM.LUT");
        return 1;
    }
    fill_names();
    /* The menu indexes choices with the saved values. */
    if((unsigned)family>=ENGINES) family=0;
    for(int e=0;e<ENGINES;e++) if((unsigned)*engines[e].pick>=(unsigned)engines[e].count) *engines[e].pick=0;
    show_engine();
    stop=0;running=1;
    if((int32_t)task_create("filmview",0x1f,0x4000,worker,NULL)<=0) {running=0;return 1;}
    burn_running=1;
    if((int32_t)task_create("filmburn",0x19,0x2000,burn_task,NULL)<=0) burn_running=0;
    menu_add("Overlay",items,COUNT(items));
    darkroom_add(names);
    return 0;
}
static unsigned stop_module(void) {
    darkroom_stop();
    enabled=0;stop=1;
    while(running || burn_running) msleep(10);
    if(custom.rgb) free((void *)custom.rgb);
    custom=(struct lut){0};loaded=-1;
    menu_remove("Overlay",items,COUNT(items));
    return 0;
}
MODULE_INFO_START()
    MODULE_INIT(start_module)
    MODULE_DEINIT(stop_module)
MODULE_INFO_END()
PROP_HANDLER(PROP_WB_MODE_LV) {wb_event(0,buf);}
PROP_HANDLER(PROP_WB_KELVIN_LV) {wb_event(1,buf);}
PROP_HANDLER(PROP_WB_MODE_PH) {wb_event(2,buf);}
PROP_HANDLER(PROP_WB_KELVIN_PH) {wb_event(3,buf);}
MODULE_PROPHANDLERS_START()
    MODULE_PROPHANDLER(PROP_WB_MODE_LV)
    MODULE_PROPHANDLER(PROP_WB_KELVIN_LV)
    MODULE_PROPHANDLER(PROP_WB_MODE_PH)
    MODULE_PROPHANDLER(PROP_WB_KELVIN_PH)
MODULE_PROPHANDLERS_END()
MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS_RAW,keys,0)
MODULE_CBRS_END()
MODULE_CONFIGS_START()
    MODULE_CONFIG(family)
    MODULE_CONFIG(stock)
    MODULE_CONFIG(recipe)
    MODULE_CONFIG(process)
    MODULE_CONFIG(lut_pick)
    MODULE_CONFIG(amount)
    MODULE_CONFIG(halation)
    MODULE_CONFIG(warmth)
    MODULE_CONFIG(saturation)
    MODULE_CONFIG(contrast)
    MODULE_CONFIG(expired)
    MODULE_CONFIG(haze)
    MODULE_CONFIG(haze_for)
    MODULE_CONFIG(grain)
    MODULE_CONFIG(halo_jpeg)
    MODULE_CONFIG(grain_jpeg)
    MODULE_CONFIG(motion_kind)
    MODULE_CONFIG(motion_wear)
    MODULE_CONFIG(preset)
    MODULE_CONFIG(lcd_only)
    MODULE_CONFIG(wb_camera)
    MODULE_CONFIG(wb_set)
    MODULE_CONFIG(wb_mode0)
    MODULE_CONFIG(wb_k0)
    MODULE_CONFIG(wb_mode1)
    MODULE_CONFIG(wb_k1)
MODULE_CONFIGS_END()
