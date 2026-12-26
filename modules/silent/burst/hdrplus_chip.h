#include "../../../src/rom_guard_5d4.h"
#ifndef HDRPLUS_CHIP_H
#define HDRPLUS_CHIP_H

/* Canon's decoder for the RAW data of a CR2, firmware 1.3.3. Input and output
 * are uncached addresses.
 *
 * The output has rows of 6896 samples, 14 bits each without gaps. The picture
 * starts at (8, 4) and fills SRM_BYTES but for a few. Or, wide, a halfword a
 * sample with 4 times its value, at (0, 0) and with any pitch. */
enum
{
    CHIP_ROW = 6896, CHIP_X = 8, CHIP_Y = 4, CHIP_SLICE = 3440,
    CHIP_PARTS = 10,            /* hardware it needs */
    CHIP_TABLE = 0xfe858dd8,    /* and their list */
    CHIP_POWER = 0x4a,
    CHIP_WAIT = 5000,           /* ms */
};
#define CHIP_AT(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define CHIP_OTHER(a) CHIP_AT(0x40000000u | (a))       /* memory of the second core */

static volatile int chip_done, chip_lost;       /* lost: started and never came back */
static uint32_t chip_try_us;
static uint32_t chip_us[8], chip_part;

static void chip_finished(uint32_t context, uint32_t arg) { chip_done = 1; }

/* Free to start. chip_part tells what was not. */
static int chip_ready(void)
{
    chip_part = 0x100;
    if (lv || RECORDING || lens_info.job_state || chip_lost) return 0;
    chip_part = 0x101;
    if (!ML5D4_CHECK(0xfe34cc38, 0x9aaf2bc4u) || !ML5D4_CHECK(0xfe858dd8, 0x6375502bu)) return 0;
    /* Set and cleared by Canon's start and stop, on this core. */
    chip_part = 0x102;
    if (CHIP_AT(0x6124) || CHIP_AT(0x6128)) return 0;
    return 1;
}

/* Whether Canon lets go of the hardware, once before a merge. Live View holds
 * some of it, and the decoder's start would wait for that for ever. Only the
 * second core knows who holds what, so this takes all parts without waiting,
 * and gives them back. */
static int chip_free(void)
{
    void *(*const make)(const uint32_t *, unsigned) = (void *)0xfe32f7a9;
    unsigned (*const take)(void *) = (void *)0xfe32f973;
    void (*const give)(void *) = (void *)0xfe32f9cd, (*const drop)(void *) = (void *)0xfe32f817;
    if (!chip_ready()) return 0;
    chip_part = 0x103;
    void *const lock = make((const uint32_t *)CHIP_TABLE, CHIP_PARTS);
    if (!lock) return 0;
    const uint32_t from = (uint32_t)get_us_clock();
    const unsigned held = take(lock);
    chip_try_us = (uint32_t)get_us_clock() - from;
    /* It gives up after 500 ms, with an old answer. Then nobody knows. */
    if (chip_try_us > 400000)
    {
        chip_lost = 1;
        return 0;
    }
    if (!held) give(lock);
    drop(lock);
    chip_part = held ? 0x104 : 0x102;
    return !held && !lv;
}

static uint32_t *chip_block, chip_from;         /* what a running decode uses */

/* wide: 0, or samples from row to row, at least CHIP_ROW. Every chip_start that
 * returns 1 needs a chip_wait before the next. */
static int chip_start(uint32_t in, uint32_t bytes, uint32_t out, unsigned wide)
{
    void (*const power_on)(uint32_t) = (void *)0xfe32cee9;
    void (*const start)(uint32_t *, void (*)(uint32_t, uint32_t), uint32_t) = (void *)0xfe34cc39;
    void (*const feed)(uint32_t *) = (void *)0xfe34cd07;
    if (chip_lost) return 0;
    uint32_t *const block = fio_malloc(256);
    if (!block) return 0;
    /* A photo just taken may still be on its way through. */
    for (unsigned ms = 0; !chip_ready(); ms += 20)
    {
        if (ms >= CHIP_WAIT || photo_stopped())
        {
            fio_free(block);
            return 0;
        }
        msleep(20);
    }
    uint32_t *const args = block, *const parts = block + 8, *const how = block + 16, *const list = block + 32, *const work = block + 40;
    const uint32_t set[12] = { out, 4, !wide, wide ? wide : CHIP_ROW, wide ? 0 : CHIP_X, wide ? 0 : CHIP_Y, CHIP_SLICE, CHIP_SLICE, 1, 0, 4544, 0 };
    for (unsigned i = 0; i < 12; i++) how[i] = set[i];
    parts[0] = 48; parts[1] = 18; parts[2] = CHIP_TABLE; parts[3] = CHIP_PARTS;
    args[0] = (uint32_t)parts; args[1] = (uint32_t)how; args[2] = 0;
    list[0] = in; list[1] = bytes;
    work[0] = (uint32_t)list; work[1] = 1;
    chip_done = 0;
    power_on(CHIP_POWER);
    start(args, chip_finished, 0);
    chip_from = (uint32_t)get_us_clock();
    chip_block = block;
    feed(work);
    return 1;
}

static int chip_wait(void)
{
    void (*const power_off)(uint32_t) = (void *)0xfe32cf6f;
    void (*const stop)(void) = (void *)0xfe34ccb9;
    uint32_t *const block = chip_block, *const args = block;
    for (unsigned ms = 0; !chip_done && ms < CHIP_WAIT; ms++) msleep(1);
    for (unsigned i = 7; i; i--) chip_us[i] = chip_us[i - 1];
    chip_us[0] = (uint32_t)get_us_clock() - chip_from;
    chip_lost = !chip_done;
    stop();
    /* If it never finished it may still write: its memory stays taken. */
    if (chip_lost) return 0;
    const int ok = !args[2];
    power_off(CHIP_POWER);
    fio_free(block);
    return ok;
}

#endif
