/** \file
 * 4K MJPEG heights for Canon's own movie recorder (5D4 1.3.3), and the shared DryosDebugMsg hook it uses.
 *
 * Canon records 4096x2160. With another height chosen, each 4K MJPEG take is encoded at 4096 x height from the
 * middle of Canon's picture, and the MOV header says so. 2160 (the default) changes nothing: no hook, no write.
 * A narrower width (3840 = UHD) is cut from the middle columns by both JPEG cores (a width shim at Canon's TCM
 * copy routine, in only around such a take). Width and height combine freely: one width x height table.
 * Tests (4096x1712 centred and, with the probe kit, 3840x2160
 * recorded on the camera 2026-12-27; other combinations: host simulation only).
 */
#ifndef _mjpeg_heights_h_
#define _mjpeg_heights_h_

#include <stdint.h>

#define MJPEG_HEIGHT_STOCK 2160

/* Heights offered, tallest first; index 0 is the stock 2160. */
int mjpeg_height_count(void);
int mjpeg_height_at(int index);

/* Chosen height (2160 = Canon's behaviour); set also chooses width 4096 (the height list is the 4096-wide sizes). Plain C, safe from the menu task in any mode. set returns 0, or
 * MJH_E_HEIGHT for a height not in the list, or MJH_E_RECORDING while a take runs (nothing changes). In photo mode
 * or another movie size the choice is kept and acts once the movie size is 4K. */
#define MJH_E_HEIGHT    (-1)
#define MJH_E_RECORDING (-2)
int mjpeg_height_get(void);
int mjpeg_height_set(int height);

/* First row of the centred picture for a height: ((2160 - height) / 2) rounded down to a multiple of 8. */
int mjpeg_height_first_row(int height);

/* Sizes: every width x height of the two lists, index 0 is Canon's 4096x2160; index = width index x height count
 * + height index (index 4 = 3840x2160, UHD). Config "movie.mjpeg.width" beside "movie.mjpeg.height". */
#define MJPEG_WIDTH_STOCK 4096
#define MJPEG_WIDTH_UHD   3840
int mjpeg_width_count(void);
int mjpeg_width_at(int index);
int mjpeg_size_count(void);
int mjpeg_size_at(int index, int *width, int *height);    /* 0; -1 out of range (Canon's size given) */
void mjpeg_size_get(int *width, int *height);
int mjpeg_size_set(int width, int height);                /* 0, MJH_E_HEIGHT (not in the table), MJH_E_RECORDING */
/* First column of the centred picture for a width: ((4096 - width) / 2) rounded down to a multiple of 16. */
int mjpeg_width_first_col(int width);
/* Width shim counts since boot (both JPEG cores, the paths of "[JPW] Core1/Core2 GO"), for a probe or the menu. */
struct mjpeg_width_stats {
    uint32_t takes, refused;
    uint32_t core1_seen, core1_changed, core2_seen, core2_changed;
    uint32_t other_jobs;        /* copies on the two paths that did not hold the take's movie job (the thumbnail) */
    uint32_t installs, removes, removes_late;   /* removes_late: removed after 10 s without the encoder going idle */
    uint32_t odd_path;          /* first non-matching copy: 1 core 1, 5 core 2, 0 none */
};
void mjpeg_width_stats(struct mjpeg_width_stats *out);

/* What happens now, for the menu. */
enum mjpeg_height_state {
    MJH_STOCK = 0,          /* 4096x2160 chosen, or not in 4K MJPEG: nothing installed */
    MJH_READY,              /* hook in, next 4K MJPEG take gets the height */
    MJH_RECORDING,          /* a take is being recorded at the chosen height */
    MJH_HELD,               /* DryosDebugMsg is hooked by something else (a USB probe): takes stay 4096x2160 */
    MJH_REFUSED,            /* the last take did not pass the checks and was recorded at 4096x2160 */
};
int mjpeg_height_state(void);
/* Why the last take was refused (MJH_R_* bits in mjpeg_heights.c), and the encoder rate word seen at the last take
 * start (frames per second x 100: 2398, 2400, 2500, 2997). */
uint32_t mjpeg_height_last_refusal(void);
uint32_t mjpeg_height_last_rate(void);

/* Shared DryosDebugMsg hook. Canon's DryosDebugMsg runs from RAM at 0xC14; one stub there calls every registered
 * filter with the caller's return address, the format string and the caller's r5, then Canon's code continues.
 * A filter must be short, must not log, allocate, take locks or call memcpy, and must compare lr first.
 * dm5d4_add returns 0, -1 when 0xC14 does not hold Canon's code (another hook, e.g. a USB probe kit), -2 when full.
 * Kits that patch 0xC14 themselves see the stub (head words differ from Canon's) and must refuse. */
typedef void (*dm5d4_filter)(uint32_t lr, uint32_t fmt, uint32_t r5);
int dm5d4_add(dm5d4_filter filter);
void dm5d4_remove(dm5d4_filter filter);
int dm5d4_installed(void);

#endif
