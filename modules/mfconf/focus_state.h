#ifndef MFCONF_FOCUS_STATE_H
#define MFCONF_FOCUS_STATE_H

/*
 * Contrast-based focus confirmation tracker.
 *
 * Input: one sharpness score per Live View sample (larger = sharper).
 * The tracker remembers the best score seen while the user turns the focus
 * ring (slowly decaying, so a new subject can take over) and the worst score
 * (the "defocused" floor). Focus is confirmed when the current score is within
 * `tolerance_pct` percent of the remembered peak and the user has moved the
 * focus far enough for the peak to be meaningful (peak/floor swing).
 *
 * Contrast cannot tell front focus from back focus; it can only tell whether
 * the image is getting sharper or softer, which is what the direction hint
 * shows.
 *
 * Pure C with no camera dependencies, so it can be unit-tested on the host.
 */

enum mf_focus_status {
    MF_UNAVAILABLE,     /* no usable image */
    MF_SEARCHING,       /* not enough focus swing seen yet */
    MF_SHARPER,         /* score rising: keep turning this way */
    MF_SOFTER,          /* score falling: turn back */
    MF_CONFIRMED,       /* at (or very near) the sharpest point seen */
};

struct mf_tracker {
    int initialized;
    int last_raw;           /* previous score x16 */
    int smoothed;           /* score x16, mean of the last two samples */
    int prev_smoothed;
    int peak;               /* x16, decays toward the current score */
    int floor;              /* x16, rises toward the current score */
    int brightness;         /* last mean luma, for scene-change reset */
    enum mf_focus_status status;
};

/* Peak/floor move 1/2^MF_DECAY_SHIFT of the gap per sample (~6 s at 20 Hz). */
#define MF_DECAY_SHIFT 7
/* Required peak/floor ratio, in percent, before confirmation is allowed. */
#define MF_MIN_SWING_PCT 115

/*
 * Sharpness of a selectable box (1/div of the frame) in a UYVY 4:2:2 image.
 * Luma is at odd byte offsets (x * 2 + 1). Returns >= 0 (larger = sharper,
 * normalised by brightness, below 2^18), or -1 if the image is too small.
 * Also returns mean luma and a content hash for frozen-buffer detection.
 */
static inline int mf_measure_at(const unsigned char *buf, int width, int height,
                             int pitch, int div, int *mean_luma,
                             unsigned int *hash_out, int grid)
{
    if (grid<0 || grid>8 || div<3 || !buf || pitch<width*2) return -1;
    int w=width/div, h=height/div;
    int x0 = ((width-w)/2 + (grid%3-1)*(width/4)) & ~1;
    int y0 = (height-h)/2 + (grid/3-1)*(height/4);

    /* At most ~160 x 120 samples so the 32-bit sums can't overflow. */
    int sx = (w / 160) & ~1, sy = h / 120;
    if (sx < 2) sx = 2;
    if (sy < 2) sy = 2;

    unsigned int sum_grad = 0, sum_luma = 0, n = 0, hash = 0;

    for (int y = y0; y < y0 + h - 2; y += sy)
    {
        const unsigned char *row = buf + y * pitch;
        const unsigned char *below = row + 2 * pitch;
        for (int x = x0; x < x0 + w - 2; x += sx)
        {
            int c = row[x * 2 + 1];
            int r = row[x * 2 + 5];       /* luma two pixels to the right */
            int b = below[x * 2 + 1];     /* luma two rows below */
            int gx = r - c, gy = b - c;
            sum_grad += (gx < 0 ? -gx : gx) + (gy < 0 ? -gy : gy);
            sum_luma += c;
            hash = hash * 31 + c;
            n++;
        }
    }
    if (n < 64) return -1;

    int mean = sum_luma / n;
    *mean_luma = mean;
    *hash_out = hash;

    /* Average gradient x256, normalised by brightness so exposure changes
     * don't look like focus changes. */
    unsigned int avg_grad_x256 = (sum_grad << 8) / n;
    return (int)(avg_grad_x256 * 16 / (mean + 16));
}

static inline int mf_measure(const unsigned char *buf, int width, int height,
                             int pitch, int div, int *mean_luma, unsigned int *hash_out)
{
    return mf_measure_at(buf,width,height,pitch,div,mean_luma,hash_out,4);
}

static inline void mf_reset(struct mf_tracker *t)
{
    t->initialized = 0;
    t->status = MF_UNAVAILABLE;
}

/*
 * Feed one sample. score >= 0 (negative = no image), brightness = mean luma
 * 0..255, tolerance_pct = how close to the peak counts as "in focus".
 * Scores must stay below about 2^20 so the percent math fits in 32 bits.
 */
static inline enum mf_focus_status mf_track(struct mf_tracker *t, int score,
                                            int brightness, int tolerance_pct)
{
    if (score < 0) { mf_reset(t); return t->status; }
    int s = score << 4;

    /* Large exposure or scene change (>25% luma): start over. */
    if (t->initialized) {
        int db = brightness - t->brightness;
        if (db < 0) db = -db;
        if (db * 4 > t->brightness + 16) t->initialized = 0;
    }

    if (!t->initialized) {
        t->initialized = 1;
        t->last_raw = t->smoothed = t->prev_smoothed = t->peak = t->floor = s;
        t->brightness = brightness;
        t->status = MF_SEARCHING;
        return t->status;
    }

    t->brightness = brightness;
    t->prev_smoothed = t->smoothed;
    t->smoothed = (s + t->last_raw) / 2;    /* short window: low lag */
    t->last_raw = s;

    if (t->smoothed > t->peak) t->peak = t->smoothed;
    else t->peak -= (t->peak - t->smoothed) >> MF_DECAY_SHIFT;

    if (t->smoothed < t->floor) t->floor = t->smoothed;
    else t->floor += (t->smoothed - t->floor) >> MF_DECAY_SHIFT;

    int swing_ok = t->peak * 100 >= (t->floor + 16) * MF_MIN_SWING_PCT;
    int enter = t->smoothed * 100 >= t->peak * (100 - tolerance_pct);
    int stay  = t->smoothed * 100 >= t->peak * (100 - 2 * tolerance_pct);

    /* Trend with a small dead band so sensor noise doesn't flicker. */
    int d = t->smoothed - t->prev_smoothed;
    int band = t->peak * tolerance_pct / 200 + 1;   /* half the tolerance */

    if (!swing_ok)
        t->status = MF_SEARCHING;
    else if (t->status == MF_CONFIRMED && stay)
        t->status = MF_CONFIRMED;
    else if (d > band)
        t->status = MF_SHARPER;     /* still climbing: the peak is ahead */
    else if (enter)
        t->status = MF_CONFIRMED;   /* stopped at the best point seen */
    else if (d < -band)
        t->status = MF_SOFTER;
    else if (t->status != MF_SHARPER)
        t->status = MF_SOFTER;      /* parked below the peak */
    return t->status;
}

#endif
