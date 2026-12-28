#pragma once
#include "film_grade.h"
#include "presets.h"

struct dark_settings {
    int engine,index,film_wb,amount,warmth,saturation,contrast,years,haze,halo,grain,mono;
};
struct dark_grade {
    struct look look;
    int halo,grain,gray,kelvin;
};
struct dark_preset {
    struct lut lut;
    struct own base;
    const char *name;
    int kelvin,halo;
};
void dark_lookup(const struct dark_settings *,struct dark_preset *,unsigned char grid[][3]);
void dark_copy(struct dark_settings *);
int dark_cube(int slot,struct lut *lut);

#ifdef DARK_CATALOG
/* Keep the large read-only tables in the live module's translation unit.
 * Generated grids belong to the caller, never to Live View. */
void dark_lookup(const struct dark_settings *s,struct dark_preset *p,unsigned char grid[][3])
{
    int i=s->index;
    memset(p,0,sizeof(*p));
    if (s->engine==0) {
        p->lut=(struct lut){9,stocks[i].rgb};
        p->name=stocks[i].name;
        p->kelvin=stocks[i].kelvin;
    } else {
        if (s->engine==2 && i>=LUTS) {
            static const char *const files[]={"LOOK1.CUBE","LOOK2.CUBE","LOOK3.CUBE","LOOK4.CUBE"};
            p->name=files[i-LUTS];
            return;
        }
        int row=i+(s->engine==1?0:s->engine==2?SONY:SONY+LUTS);
        recipe_table(row,grid);
        p->lut=(struct lut){9,grid};
        p->name=row<SONY?recipes[row].name:mix_name(row-SONY);
        i=STOCKS+row;
    }
    p->halo=stock_halation(i);
    p->base=measure(p->lut);
}
#endif

static inline void dark_set_grade(struct dark_grade *g,const struct dark_settings *s,const struct dark_preset *p)
{
    struct look *l=&g->look;
    l->lut=p->lut;
    l->strength=s->amount*64;
    l->mono=s->mono;
    l->warmth=s->warmth-p->base.warmth;
    l->saturation=gain(s->saturation,p->base.saturation);
    l->contrast=gain(s->contrast,p->base.contrast);
    g->kelvin=s->film_wb?p->kelvin:0;
    g->gray=s->mono || p->base.gray;
    g->grain=s->grain;
    g->halo=s->halo;
    l->expired=s->years || s->haze;
    if (l->expired) age_curves(l->age,p->name,g->gray,s->years,s->haze);
}
