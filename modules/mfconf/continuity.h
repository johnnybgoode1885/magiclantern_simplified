#ifndef MF_CONTINUITY_H
#define MF_CONTINUITY_H
/* Compare settings independently: compensating exposure changes may
 * still change motion, depth of field and noise. */
struct continuity {
    unsigned wb, kelvin;
    int gm, ba;
    unsigned focal, aperture, tv, iso;
};
enum { REF_WB=1, REF_SHIFT=2, REF_ZOOM=4, REF_AV=8, REF_TV=16, REF_ISO=32 };

static inline unsigned continuity_diff(struct continuity a, struct continuity b)
{
    unsigned flags=0;
    if (a.wb!=b.wb || (a.wb==9 && a.kelvin!=b.kelvin)) flags|=REF_WB;
    if (a.gm!=b.gm || a.ba!=b.ba) flags|=REF_SHIFT;
    if (a.focal!=b.focal) flags|=REF_ZOOM;
    if (a.aperture!=b.aperture) flags|=REF_AV;
    if (a.tv!=b.tv) flags|=REF_TV;
    if (a.iso!=b.iso) flags|=REF_ISO;
    return flags;
}
#endif
