/* Read the stock Imac descriptors and three Scrlt Sbk registers per bank. */
#include "dryos.h"
#include "propvalues.h"

#ifndef IMAC_READ
#define IMAC_READ(address) (*(volatile uint32_t *)(uintptr_t)(address))
#endif

#define ROW_TAG 0x49530000
#define ROW_COUNT 30

const uint32_t rawprobe_abi = 1;
static uint32_t rows[ROW_COUNT][3];
static unsigned next;
static unsigned snapshots;

static uint32_t mode_word(void)
{
    return video_mode_resolution | (video_mode_fps << 8);
}

static void snapshot(void)
{
    memset(rows, 0, sizeof(rows));
    if (IMAC_READ(0xfe234554) != 0x3c654 || IMAC_READ(0xfe1129f0) != 0x7bdc)
        return;

    rows[0][0] = 1;
    rows[0][1] = RECORDING_STATE;
    rows[0][2] = mode_word();
    if (!lv || !is_movie_mode() || rows[0][2] != 0x1903 ||
        (rows[0][1] != 0 && rows[0][1] != 2))
        return;

    rows[0][0] = 3;
    for (unsigned bank = 0; bank < 2; ++bank) {
        for (unsigned word = 0; word < 37; ++word)
            rows[1 + 13 * bank + word / 3][word % 3] =
                IMAC_READ(0x3c850 + 148 * bank + 4 * word);

        uint32_t sbk = 0xd2123010 + 0x300 * bank;
        rows[27 + bank][0] = IMAC_READ(sbk);
        rows[27 + bank][1] = IMAC_READ(sbk + 0x6c);
        rows[27 + bank][2] = IMAC_READ(sbk + 0x7c);
    }
    rows[29][0] = RECORDING_STATE;
    rows[29][1] = mode_word();
    rows[29][2] = lv && is_movie_mode();
}

void rawprobe_run(uint32_t out[4])
{
    if (!next) {
        if (snapshots >= 6) {
            memset(out, 0, 4 * sizeof(*out));
            return;
        }
        snapshot();
        ++snapshots;
    }

    out[0] = ROW_TAG | next;
    memcpy(out + 1, rows[next], sizeof(rows[next]));
    next = (next + 1) % ROW_COUNT;
}
