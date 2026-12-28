/* EOS 5D Mark IV 1.3.3 only. No exposure requests. SRM holds the shutter lock. Canon decodes
 * one full RAW into a borrowed photo buffer. The other then becomes scratch. */
#include "dryos.h"
#include "exmem.h"
#include "fio-ml.h"
#include "lens.h"
#include "shoot.h"
#include "zebra.h"
#include "property.h"
#include "menu.h"
#include "module.h"
#include "propvalues.h"
#include "tasks.h"
#include "timer.h"
#define HD_SKIP_DECODE_ASM
#include "dark_render.h"
#include "dark_names.h"
#include "../silent/burst/hdrplus_srm.h"

int task_create_optional(const char *,uint32_t,uint32_t,void (*)(void *),void *);
extern volatile int hdrplus_running __attribute__((weak));
static volatile int *volatile dark_peer=&hdrplus_running;
static volatile int running,cancelled,closing;
static volatile unsigned progress;
static const char *volatile result="Ready";
static char saved[64];
static int number;
static struct dark_settings settings={.amount=4};
static const char *(*labels)[STOCKS];
static int picks[4];
static const int counts[4]={STOCKS,SONY,LUTS+4,PROCESSES};
static struct menu_entry lab[];
static int previous=-1,old_age=-1,old_mono=-1,absolute_cube;
static struct dark_preset selected;
static unsigned char preview_grid[729][3];

/* Only selection and age changes restore defaults. Repainting the menu or
 * developing the same file again must keep all manual adjustments. */
static void dark_refresh(int copy)
{
    struct dark_settings *s=&settings;
    struct menu_entry *item=&lab[0].children[3];
    int e=s->engine;
    item->priv=&picks[e];
    item->choices=labels[e];
    item->max=counts[e]-1;
    s->index=picks[e];
    int key=e*STOCKS+s->index;
    if (key!=previous || copy) {
        dark_lookup(s,&selected,preview_grid);
        absolute_cube=copy && !selected.lut.rgb;
        if (!copy) {
            s->warmth=selected.base.warmth;
            s->saturation=selected.base.saturation;
            s->contrast=selected.base.contrast;
            s->halo=selected.halo;
        }
    }
    if (!copy && (key!=previous || old_age!=s->years || old_mono!=s->mono)) {
        s->grain=own_grain(selected.name,s->years);
        s->haze=own_haze(selected.name,s->mono || selected.base.gray,s->years);
    }
    previous=key;
    old_age=s->years;
    old_mono=s->mono;
}
static MENU_SELECT_FUNC(copy_film)
{
    dark_copy(&settings);
    picks[settings.engine]=settings.index;
    dark_refresh(1);
    if (!running) result="Look copied";
}
static MENU_UPDATE_FUNC(refresh_look) { dark_refresh(0); }
static MENU_UPDATE_FUNC(dark_wb)
{
    if (settings.film_wb && selected.kelvin) MENU_SET_VALUE("Film, %dK",selected.kelvin);
    else MENU_SET_VALUE("As shot");
}
static MENU_UPDATE_FUNC(dark_haze) { MENU_SET_VALUE("%d.%d%%",settings.haze/2,settings.haze%2*5); }
static MENU_UPDATE_FUNC(dark_years) {
    dark_refresh(0);
    MENU_SET_VALUE("%d years",settings.years);
}


static int photo_stopped(void)
{
    return cancelled || closing || ml_shutdown_requested || lv || RECORDING || is_movie_mode() || lens_info.job_state;
}
#include "../silent/burst/hdrplus_chip.h"

/* Same cache handoff as HDR+ Quick on the 5D4's R4. */
static void dark_sync(void)
{
    asm volatile("dsb" ::: "memory");
    for (uint32_t way=0;way<4;way++)
        for (uint32_t set=0;set<128;set++)
            asm volatile("mcr p15, 0, %0, c7, c14, 2" :: "r"(way<<30|set<<5) : "memory");
    asm volatile("dsb" ::: "memory");
}

#include "dark_job.h"

static void dark_release(void)
{
    uint32_t flags=cli();
    if (dark_peer && !chip_lost && !srm_late && srm_pending<0) *dark_peer=0;
    running=0;
    sei(flags);
}

static void dark_task(void *arg)
{
    struct dark_job *job=arg;
    active=job;
    struct dark_preset preset;
    dark_lookup(&job->settings,&preset,job->grid);
    int cube=!preset.lut.rgb;
    const char *error=NULL;
    if (cube && !job->settings.mono) {
        if (dark_cube(job->settings.index-LUTS,&preset.lut)!=1) error="Cannot load LUT";
        else {
            struct own base=measure(preset.lut);
            /* A directly selected file has neutral trim sliders until read.
             * Copied live sliders are already relative to the measured LUT. */
            if (job->absolute_cube) preset.base=base;
            else preset.base.gray=base.gray;
        }
    }
    if (!error) {
        job->name=preset.name;
        dark_set_grade(&job->frame.film,&job->settings,&preset);
        job->io=fio_malloc(IO_BYTES);
        error=job->io?dark_develop(job):"No read buffer";
    }
    if (cube && preset.lut.rgb) free((void *)preset.lut.rgb);
    if (job->file) FIO_CloseFile(job->file);
    if (job->io) fio_free(job->io);
    if (!chip_lost && (srm_locked || srm_count || srm_pending>=0)) {
        dark_sync();
        srm_give();
    }
    if (cancelled && error) error="Cancelled";
    if (chip_lost || srm_late || srm_pending>=0) error="Restart camera";
    if (!ml_shutdown_requested && !closing)
        NotifyBox(6000,"Darkroom: %s",error?error:saved);
    result=error?error:"Saved";
    active=NULL;
    free(job);
    dark_release();
}

static MENU_SELECT_FUNC(develop)
{
    if (running) {cancelled=1;return;}
    if (closing || chip_lost || srm_late || srm_pending>=0) {result="Restart camera";return;}
    cancelled=0;
    if (photo_stopped() || get_halfshutter_pressed() || (icu_uilock&UILOCK_SHUTTER)) {
        result="Idle photo mode only";return;
    }
    struct card_info *card=get_shooting_card();
    const char *dir=card?get_dcim_dir():NULL;
    if (!dir || strlen(dir)>=40 || (dir[0]!='A' && dir[0]!='B')) {
        result="Check shooting card";return;
    }
    struct dark_job *job=malloc(sizeof(*job));
    if (!job) {result="Out of memory";return;}
    memset(job,0,sizeof(*job));
    job->card=card;
    job->requested=number;
    dark_refresh(0);
    job->settings=settings;
    job->absolute_cube=absolute_cube;
    snprintf(job->dir,sizeof(job->dir),"%s",dir);
    uint32_t flags=cli();
    int busy=running || closing || (dark_peer && *dark_peer);
    if (!busy) {
        running=1;
        if (dark_peer) *dark_peer=1;
    }
    sei(flags);
    if (busy) {free(job);result="HDR+ busy";return;}
    progress=0;
    if (!task_create_optional("FilmLab",0x1e,0x8000,dark_task,job)) {
        free(job);result="No task slot";dark_release();
    }
}

static MENU_UPDATE_FUNC(dark_status)
{
    if (running) {
        MENU_SET_NAME("Cancel development");
        MENU_SET_VALUE("%s %u%%",cancelled?"Stopping":"Working",progress);
    } else {
        MENU_SET_VALUE("%s",result);
        if (saved[0]) MENU_SET_HELP("Last saved: %s",saved);
    }
}
static MENU_UPDATE_FUNC(dark_number)
{
    if (number) MENU_SET_VALUE("%04d",number);
    else MENU_SET_VALUE("Newest");
}

static struct menu_entry lab[]={{
    .name="Darkroom",.select=menu_open_submenu,.depends_on=DEP_PHOTO_MODE,
    .help="Develop an existing CR2 into a full-size Filmlook JPEG.",
    .children=(struct menu_entry[]){
        {.name="CR2 number",.priv=&number,.max=9999,.update=dark_number,
         .help="Current photo folder. Zero picks the newest RAW.",
         .help2="The chosen number stays for the next development."},
        {.name="Copy Filmlook",.select=copy_film,.icon_type=IT_ACTION,
         .help="Copy the Film simulation settings into Darkroom.",
         .help2="Grain and halation amounts apply even if capture is OFF."},
        {.name="Engine",.priv=&settings.engine,.max=3,.update=refresh_look,
         .choices=CHOICES("M-Film","Sony inspired","Custom LUT","Color process")},
        {.name="Film stock",.priv=&picks[0],.max=STOCKS-1,.update=refresh_look,
         .help="Resets color, haze, halation and grain to stock defaults."},
        {.name="White balance",.priv=&settings.film_wb,.max=1,.update=dark_wb,
         .choices=CHOICES("As shot","Film"),.help="Film uses the M-Film stock Kelvin. Others use as shot."},
        {.name="Strength",.priv=&settings.amount,.max=4,.choices=CHOICES("0%","25%","50%","75%","100%")},
        {.name="Warmth",.priv=&settings.warmth,.min=-5,.max=5},
        {.name="Saturation",.priv=&settings.saturation,.min=-5,.max=5},
        {.name="Contrast",.priv=&settings.contrast,.min=-5,.max=5},
        {.name="Expired",.priv=&settings.years,.max=EXPIRED_MAX,.update=dark_years,
         .help="Years past expiry. Resets haze and grain."},
        {.name="Haze",.priv=&settings.haze,.max=HAZE_MAX,.update=dark_haze},
        {.name="Halation",.priv=&settings.halo,.max=3,.choices=CHOICES("OFF","Low","Medium","High"),
         .help="Bake highlight glow into this print before grain."},
        {.name="Grain",.priv=&settings.grain,.max=GRAIN_MAX,.icon_type=IT_PERCENT_OFF,
         .help="Bake grain into this print. Zero turns it off."},
        {.name="Monochrome",.priv=&settings.mono,.max=1,.update=refresh_look,.choices=CHOICES("OFF","ON"),
         .help="Bypass color grading. Keep aging, haze, glow and grain."},
        {.name="Develop JPEG",.select=develop,.update=dark_status,.icon_type=IT_ACTION,
         .help="Leave Live View. SET saves a new 6720x4480 JPEG.",
         .help2="Keep power on. SET again cancels. See DARKROOM on the card."},
        MENU_EOL
    }
}};

void darkroom_add(const char *names[][STOCKS])
{
    if (!is_camera("5D4","1.3.3")) return;
    closing=0;
    labels=names;
    dark_refresh(0);
    menu_add("Shoot",lab,COUNT(lab));
}
void darkroom_stop(void)
{
    if (!labels) return;
    closing=cancelled=1;
    menu_remove("Shoot",lab,COUNT(lab));
    while (running) msleep(20);
    labels=NULL;
}
