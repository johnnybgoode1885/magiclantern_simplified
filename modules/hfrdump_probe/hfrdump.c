/* hfrdump: READ-ONLY snapshot of LvHeadControl / sensor-clock RAM state.
 * Plain cached RAM reads only (no MMIO, no writes outside this module).
 * First call takes a snapshot into a static buffer; every call returns the
 * next 4 words. Leaves no task, timer or callback. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;

extern int video_mode_fps, video_mode_resolution, video_mode_crop;

#define MAXW 0x2000               /* 32 KiB */
static uint32_t buf[MAXW];
static unsigned int nw, cursor;
static int taken;

static int ram_ok(uint32_t a, uint32_t len)
{
    if ((a & 3) || len == 0 || len > 0x4000 || a >= 0x80000000) return 0;
    uint32_t p = a & 0x3FFFFFFF;
    return p >= 0x4000 && p + len <= 0x40000000 && p + len > p;
}

static void put(uint32_t w) { if (nw < MAXW) buf[nw++] = w; }

/* Section: tag, address, length in bytes, then the words (0 words if invalid). */
static void sect(uint32_t tag, uint32_t a, uint32_t len)
{
    int ok = ram_ok(a, len) && nw + 3 + len / 4 <= MAXW;
    put(tag); put(a); put(ok ? len : 0);
    if (ok) for (uint32_t i = 0; i < len; i += 4) put(*(volatile uint32_t *)(a + i));
}

static void snapshot(void)
{
    put(0x44524648);                                  /* 'HFRD' */
    put(1);                                           /* format version */
    put(get_ms_clock());
    put((!!lv) | (!!is_movie_mode() << 1) | (!!RECORDING << 2));
    put(video_mode_fps); put(video_mode_resolution); put(video_mode_crop);
    put(*(volatile uint32_t *)0x1362C);               /* LvPath scan mode */
    sect(0x4C564844, 0x12F00, 0x600);                 /* LVHD lvhead 12F38/12F88 */
    sect(0x504C4C43, 0x76A0, 0x100);                  /* PLLC clock-chip lists */
    sect(0x4C495053, 0x13760, 0x80);                  /* LIPS lipsync */
    sect(0x564D4F44, 0x364B4, 0x40);                  /* VMOD video mode copy */
    sect(0x4C565054, 0x13600, 0x100);                 /* LVPT lvpath */
    sect(0x484D4447, 0x21A54, 0x80);                  /* HMDG */
    static const struct { uint32_t tag, off, len; } pp[] = {
        {0x4D4F4445, 0x0C, 0x800},                    /* MODE 30039 */
        {0x50323820, 0x28, 0x400},                    /* P28 */
        {0x434D4F53, 0x2C, 0x4000},                   /* CMOS 10022 */
        {0x49464520, 0x30, 0x1000},                   /* IFE 1001F */
    };
    for (unsigned int i = 0; i < COUNT(pp); i++)
    {
        uint32_t p = *(volatile uint32_t *)(0x12F38 + pp[i].off);
        put(0x50545220); put(pp[i].tag); put(p);      /* 'PTR ' tag value */
        sect(pp[i].tag, p, pp[i].len);
    }
    put(0x454E4421);                                  /* 'END!' */
    buf[0] = 0x44524648;
}

void rawprobe_run(uint32_t result[4])
{
    if (!taken) { taken = 1; nw = 0; snapshot(); cursor = 0; }
    for (int i = 0; i < 4; i++)
    {
        result[i] = cursor < nw ? buf[cursor] : 0;
        cursor++;
    }
    if (cursor >= nw) taken = 0;          /* next request takes a fresh snapshot */
}
