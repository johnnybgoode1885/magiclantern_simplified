/* 5D4 1.3.3 stock 4K25 idle Live View. Synchronous rawusb reload probe. */
#include "dryos.h"
#include "propvalues.h"

#ifndef MMIO
#define MMIO(address) (*(volatile uint32_t *)(uintptr_t)(address))
#endif

#define SMASH0 0xd2123a00u
#define SKLTN0 0xd2120400u
#define BANK_STRIDE 0x100u
#define SMASH_SIZE 0x28u
#define SMASH_LINE 0x30u
#define SKLTN_INPUT 0x04u
#define STOCK_SMASH 0x086f080fu
#define STOCK_SKLTN 0x080f086fu
#define LINE_WORD(width) (0x1ffu + 16u * (width))
#define STOCK_LINE LINE_WORD(2064)

#define ROW_TAG 0x53570000u
#define SAMPLE_MS 10
#define HOLD_MS 1000u
#define MAX_SAMPLES 101u
#define MAX_ROWS (3u + 2u * MAX_SAMPLES)

enum status {
    OK = 1, BAD_ROM, BAD_MODE, BAD_STOCK, STATE_CHANGED,
    CLOCK_TIMEOUT, RESTORE_FAILED, APPLY_FAILED, FINISHED
};

const uint32_t rawprobe_abi = 1;
static const unsigned widths[] = { 0, 2112, 2176, 2304 };
static const uint32_t targets[] = {
    SMASH0 + SMASH_LINE, SKLTN0 + SKLTN_INPUT, SMASH0 + SMASH_SIZE
};
static const uint32_t stock[] = { STOCK_LINE, STOCK_SKLTN, STOCK_SMASH };
static uint32_t rows[MAX_ROWS][3];
static unsigned step, cursor, count;

static int idle_4k25(void)
{
    return lv && !lv_paused && is_movie_mode() &&
           video_mode_resolution == 3 && video_mode_fps == 25 &&
           !RECORDING_STATE;
}

static int other_geometry_stock(void)
{
    return MMIO(SKLTN0) == 4 && MMIO(SKLTN0 + BANK_STRIDE) == 4 &&
           MMIO(SKLTN0 + BANK_STRIDE + SKLTN_INPUT) == STOCK_SKLTN &&
           MMIO(SMASH0 + BANK_STRIDE + SMASH_SIZE) == STOCK_SMASH &&
           MMIO(SMASH0 + BANK_STRIDE + SMASH_LINE) == STOCK_LINE;
}

static int stock_geometry(void)
{
    return other_geometry_stock() && MMIO(targets[0]) == stock[0] &&
           MMIO(targets[1]) == stock[1] && MMIO(targets[2]) == stock[2];
}

static unsigned dump_bank(unsigned word, uint32_t base, unsigned words)
{
    for (unsigned i = 0; i < words; ++i, ++word)
        rows[1 + word / 3][word % 3] = MMIO(base + 4 * i);
    return word;
}

static void snapshot(void)
{
    unsigned word = 0;
    for (unsigned i = 0; i < 4; ++i)
        word = dump_bank(word, SMASH0 + BANK_STRIDE * i, 17);
    for (unsigned i = 0; i < 2; ++i)
        word = dump_bank(word, SKLTN0 + BANK_STRIDE * i, 18);
    count += (word + 2) / 3;
}

static void read_triplet(uint32_t values[3])
{
    for (unsigned i = 0; i < 3; ++i)
        values[i] = MMIO(targets[i]);
}

static enum status test_width(unsigned width)
{
    const uint32_t trial[] = {
        LINE_WORD(width), ((width - 1) << 16) | 0x086fu,
        0x086f0000u | (width - 1)
    };
    enum status result = CLOCK_TIMEOUT;
    unsigned written = 0;
    uint32_t start = get_ms_clock();

    /* Stop widening if Canon changes modes between writes. Every write
     * that ran is handled by the same cleanup path. */
    for (; written < 3; ++written) {
        if (!idle_4k25() || !other_geometry_stock() ||
            MMIO(targets[written]) != stock[written]) {
            result = STATE_CHANGED;
            break;
        }
        MMIO(targets[written]) = trial[written];
    }
    __asm__ volatile("dsb sy" ::: "memory");
    if (written == 3) {
        for (unsigned sample = 0; sample < MAX_SAMPLES; ++sample) {
            uint32_t elapsed = (uint32_t)get_ms_clock() - start;
            uint32_t *values = rows[count++];
            read_triplet(values);
            unsigned changed = 0;
            for (unsigned i = 0; i < 3; ++i)
                if (values[i] != trial[i])
                    changed |= 1u << i;
            rows[count][0] = elapsed;
            rows[count][1] = changed;
            rows[count++][2] = RECORDING_STATE;

            if (!idle_4k25() || !other_geometry_stock()) {
                result = STATE_CHANGED;
                break;
            }
            if (sample == 0 && changed) {
                result = APPLY_FAILED;
                break;
            }
            if (elapsed >= HOLD_MS) {
                result = OK;
                break;
            }
            if (sample + 1 < MAX_SAMPLES)
                msleep(SAMPLE_MS);
        }
    }

    /* Restore producer geometry first. If Canon replaced a word with a
     * different mode's value, retain that value and report failed restore. */
    while (written) {
        --written;
        if (MMIO(targets[written]) == trial[written])
            MMIO(targets[written]) = stock[written];
    }
    __asm__ volatile("dsb sy" ::: "memory");
    read_triplet(rows[count++]);
    if (!stock_geometry())
        result = RESTORE_FAILED;
    return result;
}

static void run_step(void)
{
    enum status result;
    count = 1;
    if (step >= sizeof(widths) / sizeof(widths[0])) {
        rows[0][0] = FINISHED;
        rows[0][1] = 0;
        rows[0][2] = 1;
        return;
    }

    if (MMIO(0xfe234554u) != 0x0003c654u ||
        MMIO(0xfe236d08u) != 0xd2123000u ||
        MMIO(0xfe25bdd8u) != SKLTN0)
        result = BAD_ROM;
    else if (!idle_4k25())
        result = BAD_MODE;
    else if (!step) {
        snapshot();
        result = idle_4k25() && stock_geometry() ? OK : BAD_STOCK;
    } else if (!stock_geometry())
        result = BAD_STOCK;
    else
        result = test_width(widths[step]);

    rows[0][0] = result;
    rows[0][1] = widths[step];
    rows[0][2] = count;
}

void rawprobe_run(uint32_t out[4])
{
    if (!cursor)
        run_step();
    out[0] = ROW_TAG | (step << 8) | cursor;
    for (unsigned i = 0; i < 3; ++i)
        out[i + 1] = rows[cursor][i];
    if (++cursor == count) {
        cursor = 0;
        if (rows[0][0] != OK)
            step = sizeof(widths) / sizeof(widths[0]);
        else
            ++step;
    }
}
