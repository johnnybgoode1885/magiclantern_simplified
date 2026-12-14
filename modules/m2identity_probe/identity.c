/* 5D4.133. Observe the stock FHD25 -> 4K25 transition and settled timing.
 * One-shot identity control. Redirect seven list slots to identical RAM copies. */
#include "dryos.h"
#include "propvalues.h"

#ifndef READ_WORD
#define READ_WORD(a) (*(volatile const uint32_t *)(uintptr_t)(a))
#endif

#define PEPPER 0x406a6fa0u
#define SHADOW 0x40d6c000u
/* slot offset, ROM 4K list, list length in words (incl. terminator) */
static const uint32_t slots[7][3] = {
    {0x074, 0xfee31494, 4}, {0x08c, 0xfee3108c, 4}, {0x0a4, 0xfee319ac, 4},
    {0x0d4, 0xfee311fc, 18}, {0x104, 0xfee3112c, 4}, {0x164, 0xfee31524, 14},
    {0x2cc, 0xfee31a3c, 4} };


/* Keep copies alive until reboot. A driver may retain the pointers after
 * rawusb unloads the probe. Isolate cache lines from unrelated heap data. */
static uint32_t copies[7];

static int prepare_copies(void)
{
    void *block = malloc(7 * 96 + 32);
    if (!block)
        return 0;
    uintptr_t aligned = ((uintptr_t)block + 31) & ~(uintptr_t)31;
    for (unsigned i = 0; i < 7; ++i) {
        uint32_t *list = (uint32_t *)(aligned + i * 96);
        unsigned words = slots[i][2];
        for (unsigned j = 0; j < words; ++j)
            list[j] = READ_WORD(slots[i][1] + j * 4);
        if (list[words - 2] != 0xffffffff || list[words - 1] != 0xffffffff)
            return 0;
        for (uintptr_t line = (uintptr_t)list; line < (uintptr_t)(list + words); line += 32)
            asm volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(line) : "memory");
        asm volatile("dsb" ::: "memory");
        copies[i] = (uint32_t)(uintptr_t)list | 0x40000000;
        for (unsigned j = 0; j < words; ++j)
            if (READ_WORD(copies[i] + j * 4) != READ_WORD(slots[i][1] + j * 4))
                return 0;
    }
    return 1;
}

static int original_slots(void)
{
    for (unsigned i = 0; i < 7; ++i)
        if (READ_WORD(PEPPER + slots[i][0]) != slots[i][1])
            return 0;
    return 1;
}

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

    if (READ_WORD(PEPPER + 0x164) != 0xfee3155c || !prepare_copies())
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
        if (!rows[55][0] && slot == 0xfee31524 && !flag &&
            original_slots() && !READ_WORD(0x13608)) {
            for (unsigned i = 0; i < 7; ++i)
                *(volatile uint32_t *)(uintptr_t)(PEPPER + slots[i][0]) = copies[i];
            asm volatile("dsb" ::: "memory");
            row(55, 1, (uint32_t)get_ms_clock() - start, copies[5]);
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
    for (unsigned i = 0; i < 7; ++i)
        rows[39 + i / 3][i % 3] = READ_WORD(PEPPER + slots[i][0]);
    for (unsigned i = 0; i < 33; ++i)
        rows[42 + i / 3][i % 3] = READ_WORD(SHADOW + 0x42914 + 4 * i);

    for (unsigned i = 0; i < 7; ++i)
        rows[56 + i / 3][i % 3] = copies[i];
    if (READ_WORD(0x13684) == 0x406a73a0 && READ_WORD(0x13688) == 0x406a7420 &&
        READ_WORD(0x1368c) == 0x406a74a0)
        row(59, READ_WORD(0x406a73c0), READ_WORD(0x406a7440), READ_WORD(0x406a74bc));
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
    static int taken;
    if (!taken) {
        taken = 1;
        capture();
    }
    out[0] = 0x49440000 | cursor;
    memcpy(out + 1, rows[cursor], sizeof(rows[cursor]));
    cursor = (cursor + 1) % ROWS;
}
