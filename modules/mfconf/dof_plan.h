#ifndef MF_DOF_PLAN_H
#define MF_DOF_PLAN_H
#include <stdint.h>

/* Asintes focus_calc_dof uses a 550 nm wavelength. Blur diameter in
 * tenths of a micron, rounded up. Use whole microns for a conservative
 * defocus allowance, including the manual stack calculation. */
static inline unsigned airy_tenths(unsigned n10)
{
    if (n10 < 7 || n10 > 990) return 0;
    return (244u*550*n10+99999)/100000;
}

static inline unsigned defocus_um(unsigned coc, unsigned n10)
{
    unsigned blur = airy_tenths(n10);
    if (!blur || !coc || coc > 30 || blur >= coc*10) return 0;
    unsigned remaining = coc*coc*100 - blur*blur;
    while (coc*coc*100 > remaining) coc--;
    return coc;
}

/* Geometric model from Asintes focus_calc_dof. Sensor-plane distances in
 * mm, except the lens reports (cm). Reserve ~0u for optical infinity. */
struct dof_range { unsigned hyper, near_mm, far_mm; };

static inline struct dof_range dof_range_at(unsigned f, unsigned n10,
                                           unsigned um, unsigned cm)
{
    struct dof_range r = {0};
    if (!f || f > 1000 || n10 < 7 || n10 > 990 ||
        (!um || um > 30)) return r;
    uint64_t h = f + (10000ULL*f*f)/(n10*um);
    if (h <= f) return r;
    r.hyper = h + f;
    if (cm == 65535)
    {
        r.near_mm = h + f;
        r.far_mm = ~0u;
    }
    else if (cm <= 65534 && cm*10 > 2*f)
    {
        uint64_t d = cm*10 - f;
        r.near_mm = f + (d*h - f*f)/(h+d-2*f);
        if (d >= h) r.far_mm = ~0u;
        else
        {
            uint64_t far_mm = f + (d*(h-2*f) + f*f)/(h-d);
            r.far_mm = far_mm >= ~0u ? ~0u-1 : far_mm;
        }
    }
    return r;
}

/* Manual near-to-far stack. Aim the next near boundary halfway from
 * current focus to its far boundary. Search in whole cm, never overshoot
 * the farther mark. Zero means no valid step. */
static inline unsigned dof_next(unsigned f, unsigned n10, unsigned um,
                                unsigned cm, unsigned end)
{
    if (cm >= end || end > 65535) return 0;
    struct dof_range r = dof_range_at(f,n10,um,cm);
    if (!r.far_mm) return 0;
    if (r.far_mm == ~0u) return end;
    unsigned limit = cm*10 + (r.far_mm-cm*10)/2;
    unsigned lo = cm, hi = end;
    while (lo < hi)
    {
        unsigned mid = (lo+hi+1)/2;
        if (dof_range_at(f,n10,um,mid).near_mm <= limit) lo = mid;
        else hi = mid-1;
    }
    return lo == cm ? 0 : lo;
}
#endif
