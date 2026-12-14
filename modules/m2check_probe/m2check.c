/* 5D4.133. Observe the stock FHD25 -> 4K25 transition and settled timing.
 * Read Canon RAM and ROM only. No pointer redirects, MMIO or persistent tasks. */
#include "dryos.h"
#include "propvalues.h"

#ifndef READ_WORD
#define READ_WORD(a) (*(volatile const uint32_t *)(uintptr_t)(a))
#endif

#define PEPPER 0x406a6fa0u
#define SHADOW 0x40d6c000u
#define EVENTS 32
#define ROWS 60
const uint32_t rawprobe_abi = 1;
static uint32_t rows[ROWS][3];
static unsigned cursor;

static void row(unsigned index, uint32_t a, uint32_t b, uint32_t c)
{
    rows[index][0] = a;
    rows[index][1] = b;
    rows[index][2] = c;
}

static int stock_4k(void)
{
    return lv && is_movie_mode() && !RECORDING_STATE &&
           video_mode_resolution == 3 && video_mode_fps == 25 &&
           READ_WORD(0x1362c) == 11 && READ_WORD(0x1367c) == PEPPER &&
           READ_WORD(0x9fe8) == SHADOW;
}

static void capture(void)
{
    memset(rows, 0, sizeof(rows));
    if (READ_WORD(0xfe20c6b8) != 0xf8400050 || READ_WORD(0xfe20bc60) != 0x13600 ||
        READ_WORD(0xfe20cb80) != 0x1362c)
        return;

    row(0, 1, READ_WORD(0x1367c), READ_WORD(0x9fe8));
    if (RECORDING_STATE || video_mode_resolution != 0 || video_mode_fps != 25 ||
        READ_WORD(0x1367c) != PEPPER || READ_WORD(0x9fe8) != SHADOW)
        return;

    rows[0][0] = 2;
    uint32_t start = get_ms_clock();
    uint32_t changes = 0, samples = 0;
    while ((uint32_t)get_ms_clock() - start < 10000) {
        if (RECORDING_STATE || READ_WORD(0x1367c) != PEPPER)
            return;
        uint32_t slot = READ_WORD(PEPPER + 0x164);
        uint32_t flag = READ_WORD(0x13608);
        if (!changes || slot != rows[changes][1] || flag != rows[changes][2]) {
            if (changes == EVENTS)
                return;
            ++changes;
            row(changes, (uint32_t)get_ms_clock() - start, slot, flag);
            rows[33][0] = changes;
        }
        ++samples;
        msleep(1);
    }
    row(33, changes, samples, READ_WORD(0x1362c));
    if (!stock_4k())
        return;

    rows[0][0] = 3;
    row(34, READ_WORD(0x13658), READ_WORD(0x1365c), READ_WORD(0x842c));
    row(35, READ_WORD(0x47bf0), READ_WORD(0x47bf4), READ_WORD(0x12f74));
    row(36, READ_WORD(0x47bf8), READ_WORD(0x47bfc), READ_WORD(0x12ff8));
    /* The address words are at 13034/54/74, the values one word later. */
    row(37, READ_WORD(0x13038), READ_WORD(0x13058), READ_WORD(0x13078));
    row(38, READ_WORD(SHADOW + 0x820c), READ_WORD(SHADOW + 0x26410),
        READ_WORD(SHADOW + 0x58010));
    static const uint32_t slots[] = {0x74, 0x8c, 0xa4, 0xd4, 0x104, 0x164, 0x2cc};
    for (unsigned i = 0; i < 7; ++i)
        rows[39 + i / 3][i % 3] = READ_WORD(PEPPER + slots[i]);
    for (unsigned i = 0; i < 33; ++i)
        rows[42 + i / 3][i % 3] = READ_WORD(SHADOW + 0x42914 + 4 * i);

    uint32_t minimum = READ_WORD(0x12f74), maximum = minimum;
    uint32_t last = READ_WORD(0x47704), transitions = 0;
    start = get_ms_clock();
    while ((uint32_t)get_ms_clock() - start < 2000) {
        if (!stock_4k())
            return;
        uint32_t lines = READ_WORD(0x12f74);
        if (lines < minimum) minimum = lines;
        if (lines > maximum) maximum = lines;
        uint32_t buffer = READ_WORD(0x47704);
        if (buffer != last) ++transitions;
        last = buffer;
        msleep(2);
    }
    row(53, minimum, maximum, transitions);
    row(54, (uint32_t)get_ms_clock() - start, READ_WORD(0x13658), READ_WORD(0x1365c));
    if (stock_4k())
        rows[0][0] = 4;
}

void rawprobe_run(uint32_t out[4])
{
    if (!cursor)
        capture();
    out[0] = 0x4d320000 | cursor;
    memcpy(out + 1, rows[cursor], sizeof(rows[cursor]));
    cursor = (cursor + 1) % ROWS;
}
