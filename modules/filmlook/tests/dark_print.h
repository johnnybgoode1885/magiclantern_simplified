#define DARK_CATALOG
#include "../dark_render.h"
static void print_setup(struct dark_frame *d,int index,unsigned char grid[][3])
{
    struct dark_settings s={.index=index,.amount=4};
    struct dark_preset p;
    dark_lookup(&s,&p,grid);
    s.warmth=p.base.warmth;
    s.saturation=p.base.saturation;
    s.contrast=p.base.contrast;
    if (!index) {
        s.amount=3; s.warmth=2; s.saturation=-2; s.contrast=1;
        s.grain=14; s.halo=3; s.years=6; s.haze=4;
    } else {s.grain=12; s.halo=2;}
    dark_set_grade(&d->film,&s,&p);
}
