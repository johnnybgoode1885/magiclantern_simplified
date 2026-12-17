#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "config.h"
#include "propvalues.h"
#include "zebra.h"
#include "mem.h"
#include "fio-ml.h"
#include "timer.h"
#include "tasks.h"
#include "debug.h"
#define RD(addr) (*(volatile uint32_t *)(addr))
#include "matrix.h"
#include "panel.h"
#include "notify_box.h"

extern int display_is_on(void);
static CONFIG_INT("film.family", family, 0);
static CONFIG_INT("film.stock", stock, 0);
static CONFIG_INT("film.recipe", recipe, 0);
static CONFIG_INT("film.minolta", minolta, 0);
static CONFIG_INT("film.slot", slot, 0);
static CONFIG_INT("film.strength", amount, 4);
static CONFIG_INT("film.warmth",warmth,0);
static CONFIG_INT("film.saturation",saturation,0);
static CONFIG_INT("film.halation",halation,0);
static int enabled, monochrome=1, loaded=-1, last_recipe=-1;
static unsigned char sony[729][3];
static struct lut custom;
#include "keys.h"

static volatile int bypass,stop,running;
static volatile unsigned set_events,dial_events,steps;
static volatile int load_request;
static void load_cube(int index);
#include "preview.h"
#include "halo_lcd.h"

static MENU_UPDATE_FUNC(stock_name) { MENU_SET_VALUE("%s",stocks[(unsigned)stock%STOCKS].name); }
static MENU_UPDATE_FUNC(minolta_name) { MENU_SET_VALUE("%s",minolta_styles[(unsigned)minolta%MINOLTA_COUNT].name); }
static MENU_UPDATE_FUNC(recipe_name) { MENU_SET_VALUE("%s",recipes[(unsigned)recipe%SONY].name); }
static MENU_UPDATE_FUNC(summary) {
    MENU_SET_VALUE("%s",status);
    MENU_SET_HELP("SET %u, dial %u, steps %u. Apply %u, restore %u.",set_events,dial_events,steps,changes,restored);
}
static MENU_SELECT_FUNC(request) { load_request=1+slot; }

static struct menu_entry items[]={{
    .name="Film simulation",.priv=&enabled,.max=1,
    .choices=CHOICES("OFF","ON"),
    .help="SET + dial or joystick L/R. Tap SET for original.",
    .children=(struct menu_entry[]){
        {.name="Monochrome",.priv=&monochrome,.max=1,.choices=CHOICES("OFF","ON"),
         .help="Native black and white. SET + dial returns to looks."},
        {.name="Source",.priv=&family,.max=3,.choices=CHOICES("M-Film","Sony inspired","Custom LUT","Minolta / Konica")},
        {.name="M-Film stock",.priv=&stock,.max=STOCKS-1,.update=stock_name},
        {.name="Sony recipe",.priv=&recipe,.max=SONY-1,.update=recipe_name,
         .help="Approximate color. Sony Picture Effects excluded."},
        {.name="Minolta style",.priv=&minolta,.max=MINOLTA_COUNT-1,.update=minolta_name,
         .help="Creative LCD approximations. Infrared uses visible RGB."},
        {.name="Custom file",.priv=&slot,.max=3,.choices=CHOICES("LOOK1.CUBE","LOOK2.CUBE","LOOK3.CUBE","LOOK4.CUBE")},
        {.name="Load from card",.select=request,.help="Read ML/LUTS/LOOKn.CUBE. Then choose Custom LUT."},
        {.name="Strength",.priv=&amount,.max=4,.choices=CHOICES("0%","25%","50%","75%","100%")},
        {.name="Warmth",.priv=&warmth,.min=-5,.max=5,.help="Shift preview from cool to warm."},
        {.name="Saturation",.priv=&saturation,.min=-5,.max=5,.help="Adjust color before the LUT."},
        {.name="Halation",.priv=&halation,.max=3,.choices=CHOICES("OFF","Low","Medium","High"),
         .help="Red highlight glow. Color looks, idle FHD 25p LCD only."},
        {.name="Status",.update=summary,.icon_type=IT_ALWAYS_ON},MENU_EOL,
    }
}};

static void load_cube(int index) {
    loaded=-1;
    char path[]="ML/LUTS/LOOK1.CUBE";
    path[12]+=index;
    uint32_t size=0;
    if(RECORDING || FIO_GetFileSize(path,&size) || !size || size>1536*1024) {
        status="No file / too large"; return;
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
        status="Load failed"; return;
    }
    if(custom.rgb) free((void *)custom.rgb);
    custom=(struct lut){n,dst};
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
    int ready=shortcut_allowed(&s);
    if(ready && param==4) set_events++;
    if(ready && param<4) dial_events++;
    enum action a=action_for(&s,key,ready,get_ms_clock());
    if(a==PASS) return 1;
    if(a==COMPARE) bypass=!bypass;
    if(a==NEXT || a==PREV) {
        steps++;monochrome=0;
        int i=advance(current(),a==NEXT?1:-1,BUILTINS);
        if(i<STOCKS) {stock=i;family=0;}
        else if(i<STOCKS+SONY) {recipe=i-STOCKS;family=1;}
        else {minolta=i-STOCKS-SONY;family=3;}
        bypass=0;
    }
    return 0;
}
static void worker(void *unused){
    while(!stop && !ml_shutdown_requested){
        poll();
        halo_update();
        msleep(enabled || applied>=0 ? 10:100);
    }
    /* On unload there will be no next worker poll. Drain a pending reset
     * only while the panel is accessible, with a bounded wait. */
    for(int n=0;applied>=0 && n<UNLOAD_MS/10+2;n++) {
        hide();
        if(applied<0 || restore_state!=VERIFYING) break;
        msleep(10);
    }
    for(int n=0;halo && halo->visible && n<10;n++) {
        halo_submit(0);
        if(halo->visible) msleep(10);
    }
    if(halo) {free(halo);halo=NULL;}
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
    stop=0;running=1;
    if((int32_t)task_create("filmview",0x1f,0x4000,worker,NULL)<=0) {running=0;return 1;}
    menu_add("Overlay",items,COUNT(items));
    return 0;
}
static unsigned stop_module(void) {
    enabled=0;stop=1;
    while(running) msleep(10);
    if(custom.rgb) free((void *)custom.rgb);
    custom=(struct lut){0};loaded=-1;
    menu_remove("Overlay",items,COUNT(items));
    return 0;
}
MODULE_INFO_START()
    MODULE_INIT(start_module)
    MODULE_DEINIT(stop_module)
MODULE_INFO_END()
MODULE_CBRS_START()
    MODULE_CBR(CBR_KEYPRESS_RAW,keys,0)
MODULE_CBRS_END()
MODULE_CONFIGS_START()
    MODULE_CONFIG(family)
    MODULE_CONFIG(stock)
    MODULE_CONFIG(recipe)
    MODULE_CONFIG(minolta)
    MODULE_CONFIG(slot)
    MODULE_CONFIG(amount)
    MODULE_CONFIG(halation)
    MODULE_CONFIG(warmth)
    MODULE_CONFIG(saturation)
MODULE_CONFIGS_END()
