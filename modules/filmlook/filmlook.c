#include "dryos.h"
#include "module.h"
#include "menu.h"
#include "config.h"
#include "propvalues.h"
#include "zebra.h"
#include "bmp.h"
#include "mem.h"
#include "fio-ml.h"
#include "timer.h"
#include "tasks.h"
#define RD(addr) (*(volatile uint32_t *)(addr))
#include "matrix.h"
#include "panel.h"
#include "notify_box.h"

extern int display_is_on(void);
static CONFIG_INT("film.family", family, 0);
static CONFIG_INT("film.stock", stock, 0);
static CONFIG_INT("film.recipe", recipe, 0);
static CONFIG_INT("film.slot", slot, 0);
static CONFIG_INT("film.strength", amount, 4);
static CONFIG_INT("film.warmth",warmth,0);
static CONFIG_INT("film.saturation",saturation,0);
static int enabled, monochrome=1, loaded=-1, last_recipe=-1;
static unsigned char sony[729][3];
static struct lut custom;
#include "keys.h"

static volatile int bypass,stop,running;
static volatile unsigned set_events,dial_events,steps;
static int applied=-1;
static int16_t current_matrix[9];
static unsigned changes,restored;
static volatile int load_request;
static const char *status="Off";

static MENU_UPDATE_FUNC(stock_name) { MENU_SET_VALUE("%s",stocks[(unsigned)stock%STOCKS].name); }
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
        {.name="Source",.priv=&family,.max=2,.choices=CHOICES("M-Film","Sony inspired","Custom LUT")},
        {.name="M-Film stock",.priv=&stock,.max=STOCKS-1,.update=stock_name},
        {.name="Sony recipe",.priv=&recipe,.max=SONY-1,.update=recipe_name,
         .help="Approximate color. Sony Picture Effects excluded."},
        {.name="Custom file",.priv=&slot,.max=3,.choices=CHOICES("LOOK1.CUBE","LOOK2.CUBE","LOOK3.CUBE","LOOK4.CUBE")},
        {.name="Load from card",.select=request,.help="Read ML/LUTS/LOOKn.CUBE. Then choose Custom LUT."},
        {.name="Strength",.priv=&amount,.max=4,.choices=CHOICES("0%","25%","50%","75%","100%")},
        {.name="Warmth",.priv=&warmth,.min=-5,.max=5,.help="Shift preview from cool to warm."},
        {.name="Saturation",.priv=&saturation,.min=-5,.max=5,.help="Adjust color before the LUT."},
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

static int active(void) {
    return !stop && !ml_shutdown_requested && enabled && lv && !lv_paused && !RECORDING && !gui_menu_shown() &&
        display_is_on() && gui_state==0 && is_movie_mode() && video_mode_fps==25 &&
        video_mode_resolution==0 && RD(0x6fc0)==0 && owner();
}
static unsigned confirm_stock(void) {
    unsigned n=0,p=RD(0x3c938);
    for(int i=0;i<40;i++){
        msleep(10);
        if(!lv || lv_paused || !owner()) return 0;
        unsigned q=RD(0x3c938);
        if(q!=p){p=q;n=stock_controls()?n+1:0;}
    }
    return n;
}
static void fault(void){
    enabled=0;status="Restart camera";
    if(!stop && !ml_shutdown_requested) NotifyBox(3000,"Film simulation: restart camera");
}
static void hide(void){
    if(applied<0) return;
    applied=-1;
    if(!lv || !owner() || set_panel(NULL)) {fault();return;}
    if(confirm_stock()<5 || !stock_controls()) {fault();return;}
    restored++;
    status="Restored";
}
static int current(void) {
    if(family==0) return (unsigned)stock%STOCKS;
    if(family==1) return STOCKS+(unsigned)recipe%SONY;
    return STOCKS+SONY;
}
static unsigned keys(unsigned opaque) {
    const struct event *event=(const struct event *)(uintptr_t)opaque;
    if(!event) return 1;
    unsigned param=event->param;
    unsigned key=shortcut_key(param);
    if(!key) return 1;
    int ready=active();
    if(ready && param==4) set_events++;
    if(ready && param<4) dial_events++;
    static struct shortcut s;
    enum action a=action_for(&s,key,ready,get_ms_clock());
    if(a==PASS) return 1;
    if(a==COMPARE) bypass=!bypass;
    if(a==NEXT || a==PREV) {
        steps++;monochrome=0;
        int i=advance(current(),a==NEXT?1:-1,STOCKS+SONY);
        if(i<STOCKS) {stock=i;family=0;}
        else {recipe=i-STOCKS;family=1;}
        bypass=0;
    }
    return 0;
}
static void poll(void){
    static int announced;
    static unsigned last;
    if(!active()){
        hide();announced=0;bypass=0;
        if(load_request){
            int i=load_request-1;load_request=0;
            if((unsigned)i<4 && !RECORDING) load_cube(i);
        }
        return;
    }
    unsigned now=get_ms_clock();
    if(now-last<80) return;
    last=now;
    int i=current(),mono=monochrome;
    struct lut look;
    const char *name;
    if(mono) {look=(struct lut){0};name="Monochrome";}
    else if(i<STOCKS) {
        look=(struct lut){9,stocks[i].rgb};name=stocks[i].name;
    } else if(i<STOCKS+SONY) {
        int key=i-STOCKS;
        if(last_recipe!=key) {sony_table(key,sony);last_recipe=key;}
        look=(struct lut){9,sony};name=recipes[key].name;
    } else {
        if(!custom.rgb || loaded!=slot) {hide();status="Load custom LUT";return;}
        look=custom;name="Custom LUT";
    }

    int a=(unsigned)amount<=4?amount:4;
    int w=warmth>=-5 && warmth<=5?warmth:0;
    int sat=saturation>=-5 && saturation<=5?saturation:0;
    int id=((i*5+a)*11+w+5)*11+sat+5;
    if(mono) id=100000;
    if(bypass || (!mono && !a && !w && !sat)){
        hide();
        if(enabled && !announced){NotifyBox(900,"Original");announced=1;}
        return;
    }
    announced=0;
    if(applied>=0 && !panel_matches(current_matrix)){
        hide();enabled=0;return;
    }
    if(applied==id) return;
    if(applied<0){
        if(!stock_controls()){status="Non-stock panel";return;}
        if(confirm_stock()<5 || !active() || !stock_controls()) return;
    }
    int16_t m[9]={2048,0,0,0,0,0,0,0,0};
    if(!mono) fit_matrix(m,look,a*64,w,sat);
    if(!active() || bypass || mono!=monochrome || i!=current()) return;
    if(applied>=0 && !panel_matches(current_matrix)) {hide();enabled=0;return;}
    memcpy(current_matrix,m,sizeof(m));
    applied=id;
    if(set_panel(current_matrix)){hide();enabled=0;return;}
    changes++;
    status="Native";
    NotifyBox(900,"%s",name);
}
static void worker(void *unused){
    while(!stop && !ml_shutdown_requested){
        poll();
        msleep(enabled?20:100);
    }
    hide();running=0;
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
    hide();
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
    MODULE_CONFIG(slot)
    MODULE_CONFIG(amount)
    MODULE_CONFIG(warmth)
    MODULE_CONFIG(saturation)
MODULE_CONFIGS_END()
