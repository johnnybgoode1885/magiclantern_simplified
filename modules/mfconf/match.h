#ifndef MF_MATCH_H
#define MF_MATCH_H
/* Canon Tv/Av/Sv in eighth stops. Normalize Sv to ISO 100. This is
 * a settings comparison, independent of any scene metering. */
static inline int settings_ev8(int tv, int av, int iso)
{
    return (tv-56)+(av-8)-(iso-72);
}

/* Nearest third-stop ISO. Keep full stops exact and flag out-of-range
 * results so the user can decide whether to open the aperture. */
static inline int match_iso(int iso)
{
    if (iso<72 || iso>139) return 0;
    static const int offset[8]={0,0,3,3,3,5,5,8};
    return (iso & ~7) + offset[iso & 7];
}

/* Autoexpo-inspired shutter floor and ISO cap at fixed aperture. */
struct speed_plan { int tv, iso, over; };
static inline struct speed_plan speed_for(int tv, int iso, int floor_tv, int cap)
{
    struct speed_plan p={tv,iso,0};
    if (tv<floor_tv)
    {
        p.tv=floor_tv;
        p.iso=match_iso(iso+floor_tv-tv);
    }
    p.over=!p.iso || p.iso>cap;
    return p;
}
#endif
