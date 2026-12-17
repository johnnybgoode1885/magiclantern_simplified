#include "crop_guide.h"
static int movie_template,photo_template,white_template;
static struct crop_layer template_layer;
static struct menu_entry template_menu[]={{
    .name="Cropmark guides", .icon_type=IT_ALWAYS_ON,
    .help="Q for dotted movie and still guides. Normal LCD standby.",
    .children=(struct menu_entry[]){
        { .name="Movie guide", .priv=&movie_template, .max=3,
          .choices=CHOICES("OFF","Safe areas","CineScope","Phi video"),
          .help="Outer action and yellow title guides, scope or golden grid.",
          .help2="FHD and DCI preview estimates. Check recorded framing." },
        { .name="Photo guide", .priv=&photo_template, .max=3,
          .choices=CHOICES("OFF","Phi photo","Meter cross","ID portrait"),
          .help="3:2 Live View. Portrait is a composition aid only." },
        { .name="Guide color", .priv=&white_template, .max=1,
          .choices=CHOICES("Cyan","White"),
          .help="Choose contrast for the primary cropmark." },
        MENU_EOL,
    }
}};

static void template_poll(void)
{
    if (gui_menu_shown()) return;
    if (!movie_template && !photo_template && !template_layer.key) return;
    unsigned key=can_draw() && LV_NON_PAUSED && !hdmi_code && lv_dispsize==1 &&
                 !RECORDING && !get_halfshutter_pressed()
        ? crop_key(movie_template,photo_template,is_movie_mode(),video_mode_resolution,white_template)
        : 0;
    if ((key || template_layer.key) &&
        crop_paint(&template_layer,bmp_vram(),BMPPITCH,key,COLOR_CYAN,COLOR_WHITE,COLOR_YELLOW))
        ml_refresh_display_needed=1;
}
