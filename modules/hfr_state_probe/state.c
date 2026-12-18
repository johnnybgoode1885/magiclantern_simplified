/* 5D4.133 stock 100p only. Passive rawusb snapshots. No direct MMIO, hooks,
 * transfer triggers or recording control. Compare with EOS R efb84363a
 * src/rectest_r.c rr_h33w only after verifying native state. */
#include "dryos.h"
#include "propvalues.h"
#define R(a) (*(const volatile uint32_t *)(uintptr_t)(a))
extern int raw_lv_is_enabled(void);

const uint32_t rawprobe_abi = 1;
enum { BEFORE = 2, DURING = 10, AFTER = 2, ROWS = 49, TAG = 0x48530000 };
typedef uint32_t sample[ROWS][3];
static sample saved[BEFORE + DURING + AFTER], again;
static unsigned pre, rec, post, cursor, rejected;

static int stock(unsigned state) {
    return lv && !raw_lv_is_enabled() && is_movie_mode() && video_mode_resolution == 1 &&
           video_mode_fps == 100 && !video_mode_crop && (unsigned)RECORDING_STATE == state &&
           R(0x13710) == (state ? 0x10002u : 0x10003u) && R(0x1362c) == 6 &&
           R(0x13630) == (state == 0) && R(0x13658) == 2304 && R(0x1365c) == (state ? 786u : 922u);
}

static int firmware(void) {
    return R(0xfe20cb80) == 0x1362c && R(0xfe20cb84) == 0xfee30588 && R(0xfe246824) == 0x18c38 &&
           R(0xfe3579b0) == 0x47bf0 && R(0xfe5a2720) == 0x12f38 && R(0xfe20b284) == 0x135c8 &&
           R(0xfe5a2d50) == 0x567fc && R(0xfe5a2d28) == 0xfee2cae4 && R(0xfe5a2d2c) == 0xfee2c79c;
}

/* Only follow low-RAM objects, except bounded CMOS and gain records in high RAM. Never follow
 * calibration, descriptor data or MMIO pointers. */
static int low(uint32_t p, unsigned bytes) {
    unsigned phys = p & 0x3fffffff;
    return !(p & 0x80000003) && phys >= 0x4000 && phys <= 0x10000000 - bytes;
}

static void row(uint32_t r[3], uint32_t a, uint32_t b, uint32_t c) {
    r[0] = a;
    r[1] = b;
    r[2] = c;
}

/* Return the exact table index, plus the adjacent spacing. At the last
 * entry the preceding gap is informational only. No payload is read. */
static void lookup(uint32_t r[3], unsigned table, unsigned target) {
    row(r, 0xffffffff, 0, 0);
    for (unsigned i = 0; i < 22; i++) {
        unsigned a = R(table + 4 * i);
        if (a != target || !target || (target & 0x80000003) || (target & 0x3fffffff) < 0x4000)
            continue;
        if (r[0] != 0xffffffff) {
            row(r, 0xfffffffe, 0, 0);
            return;
        }
        row(r, i, a, i == 21 ? a - R(table + 80) : R(table + 4 * i + 4) - a);
    }
}

static void context(sample s, unsigned i, unsigned root, unsigned setup, unsigned frame) {
    unsigned a = R(root + 4), b = R(root + 0x14);
    row(s[i], R(root), a, b);
    row(s[i + 1], R(setup), R(frame), 0);
    row(s[i + 2], 0, 0, 0);
    row(s[i + 3], 0, 0, 0);
    if (a == s[i + 1][0] && low(a, 0x20)) {
        s[i + 1][2] = R(a);
        row(s[i + 2], R(a + 16), R(a + 20), R(a + 28));
    }
    if (b == s[i + 1][1] && low(b, 0x100))
        row(s[i + 3], R(b + 0xf0), R(b + 0xf4), R(b + 0xf8));
}

/* FE5A29F6 rotates four reference words into the selected record.
 * Only inspect a contiguous nine-entry table in the observed high RAM region. */
static void gain_reference(sample s, unsigned c, unsigned base, unsigned type) {
    unsigned code = s[21][1] & 255, flag = s[22][0];
    row(s[45], 0, 0, 0);
    row(s[46], ~0u, 0, 0);
    row(s[47], 0, 0, 0);
    row(s[48], 0, 0, 0);
    if ((type != 0 && type != 6 && type != 7) || code < 64 || code > 143 || flag > 1)
        return;
    unsigned k = R((flag ? 0xfee2cae4 : 0xfee2c79c) + 4 * (code - 64));
    if (k >= 9)
        return;
    unsigned table = 0x567fc + (type ? 0x6c : 0), first = R(table), ptr = R(table + 4 * k);
    row(s[46], k, first, ptr);
    if (first < 0x7e000000 || first > 0x7effff28 || (first & 3))
        return;
    for (unsigned i = 0; i < 9; i++)
        if (R(table + 4 * i) != first + 24 * i)
            return;
    if (ptr != first + 24 * k)
        return;
    unsigned a = c + base + 196 * k + 40, mask = 0;
    row(s[45], R(a + 4), R(a + 8), R(a + 12));
    for (unsigned i = 0; i < 4; i++) {
        unsigned ref = R(ptr + i * 4);
        if ((ref >> 22) == 0x34 + i && ((ref << 16) | (ref >> 16)) == R(a + 4 * i))
            mask |= 1u << i;
        if (i < 3)
            s[47][i] = ref;
        else
            row(s[48], ref, mask, R(a));
    }
}

static int read_state(sample s, unsigned state) {
    if (!stock(state))
        return 0;
    unsigned pp = R(0x1367c), v = R(0x13684), obj = R(0xbbdc), c = R(0x12f64);
    unsigned sh = R(0x9fe8);
    if (!low(pp, 0x2f4) || !low(v, 44) || !low(obj, 0x234) || !low(sh, 0x100000) ||
        !(sh & 0x40000000u) || R(0x41ac14b8) != (sh & 0x3fffffff) || (c & 3) || c < 0x7e000000 ||
        c > 0x7f000000 - 0x37e0 || R(pp + 0x2ec) != v)
        return 0;
    row(s[1], R(0x13710), R(0x1362c), R(0x13630));
    row(s[2], R(0x13658), R(0x1365c), R(0x136ac));
    row(s[3], R(0x136b0), R(0x136b4), R(0x136b8));
    /* FE245306 / FE246794 AE contexts. FE267864/6C frame V/IR. */
    context(s, 4, 0x18c38, 0x135e4, 0x135f4);
    context(s, 8, 0x18c1c, 0x13610, 0x13620);
    row(s[12], pp, v, R(pp + 0x2f0));
    row(s[13], R(v + 24), R(v + 32), R(pp + 0x2e0));
    unsigned other = 0;
    for (unsigned i = 0; i < 11; i++)
        if (i != 6 && i != 8)
            other |= R(v + i * 4);
    row(s[14], obj, R(obj + 12), other);
    row(s[15], R(0x47688), R(0x4768c), R(0x47690));
    lookup(s[16], obj + 0x14, s[15][1]);
    lookup(s[17], obj + 0x11c, s[15][1]);
    lookup(s[18], obj + 0x1dc, s[15][2]);
    /* Shared RAM shadow of channel 34. Configured base is not completion. */
    row(s[19], sh, R(sh + 0x26d08), R(sh + 0x26d00));
    row(s[20], R(0x41ac1b58), R(0x41ac1b60), R(0x41ac1b48));
    /* FE357850 / FE5A39AA. Compare the request with all nine bank
     * records for this readout, not just the last matching period. */
    unsigned type = R(0x47c2c);
    row(s[21], R(0x47bf0), R(0x47c00), type);
    row(s[22], R(0x47c34), R(0x12f74), R(0xed2c));
    row(s[23], c, R(c + 0xf38), R(c + 0xf3c));
    row(s[24], R(c + 0x170), R(c + 0x174), R(c + 0x3428));
    row(s[25], R(c + 0x342c), R(c + 0xf44), R(c + 0xf48));
    unsigned base = type == 0 ? 0x10c4 : 0x2c54;
    for (unsigned k = 0; k < 9; k++) {
        unsigned a = c + base + 196 * k;
        row(s[26 + 2 * k], R(a), R(a + 128), R(a + 132));
        row(s[27 + 2 * k], R(a + 40), R(a + 136), R(a + 140));
    }
    gain_reference(s, c, base, type);
    row(s[44], base, R(0x12f48), R(0x12f4c));

    return stock(state) && pp == R(0x1367c) && v == R(0x13684) && obj == R(0xbbdc) && c == R(0x12f64) &&
           sh == R(0x9fe8) && type == R(0x47c2c);
}

static int take(unsigned state) {
    uint32_t (*s)[3] = saved[pre + rec + post];
    unsigned start = get_us_clock();
    if (!read_state(s, state) || !read_state(again, state))
        return 0;
    for (unsigned i = 1; i < ROWS; i++)
        for (unsigned j = 0; j < 3; j++)
            if (s[i][j] != again[i][j])
                return 0;
    row(s[0], state, start, (uint32_t)get_us_clock() - start);
    return s[0][2] < 10000 && stock(state);
}

void rawprobe_run(uint32_t out[4]) {
    unsigned state = RECORDING_STATE;
    static unsigned started;
    if (!started) {
        started = 1;
        out[0] = (!state && firmware()) ? TAG | 0xfffd : 0;
        out[1] = out[2] = out[3] = 0;
        return;
    }
    unsigned count = pre + rec + post;
    if (post == AFTER) {
        if (state != 0) {
            out[0] = out[1] = out[2] = out[3] = 0;
            return;
        }
        if (cursor >= count * ROWS) {
            out[0] = TAG | 0xfffe;
            out[1] = out[2] = out[3] = 0;
            return;
        }
        out[0] = TAG | cursor;
        for (unsigned j = 0; j < 3; j++)
            out[j + 1] = saved[cursor / ROWS][cursor % ROWS][j];
        cursor++;
        return;
    }
    if (state > 2 || !firmware() || (pre < BEFORE && state == 2) || (post && state == 2)) {
        out[0] = 0;
        out[1] = state;
        out[2] = count;
        out[3] = rejected;
        return;
    }
    if (state == 0 && pre == BEFORE && !rec) {
        /* The first unused REC slot is scratch until the first REC sample. */
        if (take(0)) {
            for (unsigned i = 0; i < ROWS; i++)
                for (unsigned j = 0; j < 3; j++) {
                    saved[0][i][j] = saved[1][i][j];
                    saved[1][i][j] = saved[2][i][j];
                }
        } else
            rejected++;
    } else if (state != 1 && !(state == 2 && rec == DURING)) {
        unsigned *next = pre < BEFORE ? &pre : state == 2 ? &rec : &post;
        if (take(state))
            (*next)++;
        else
            rejected++;
    }
    out[0] = TAG | 0xffff;
    out[1] = (pre << 16) | (rec << 8) | post;
    out[2] = state;
    out[3] = rejected;
}
