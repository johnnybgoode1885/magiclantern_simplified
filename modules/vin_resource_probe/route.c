/* RAM-only diagnostic module: reads existing ownership/configuration.
 * No Canon API calls, DMA starts, graph claims or register writes. */
#include "dryos.h"
#include "propvalues.h"
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
const uint32_t rawprobe_abi = 1;
static uint32_t rows[24][3];
static unsigned next;
static int valid(uint32_t p)
{
    uint32_t physical = p & 0x3fffffff;
    return !(p & 0x80000003) && physical >= 0x4000 &&
           physical <= 0x04000000 - 0x100000;
}
void rawprobe_run(uint32_t out[4])
{
    if (!next) {
        memset(rows, 0, sizeof(rows));
        if (W(0xfe234554) == 0x3c654 && W(0xfe1129f0) == 0x7bdc) {
            rows[0][0] = 1;
            rows[0][1] = RECORDING_STATE;
            rows[0][2] = video_mode_resolution | (video_mode_fps << 8);
            uint32_t shadow = W(0x9fe8);
            rows[23][0] = shadow;
            if (valid(shadow)) {
                shadow |= 0x40000000;
                const uint32_t offsets[3] = {0x58a00,0x58900,0x58c00};
                for (unsigned i = 0; i < 3; ++i) {
                    rows[1+i][0] = W(shadow + offsets[i] + 8);
                    rows[1+i][1] = W(shadow + offsets[i] + 16);
                    rows[1+i][2] = W(shadow + offsets[i] + 24);
                }
                rows[4][0] = W(shadow + 0x5450);
                rows[4][1] = W(shadow + 0x5454);
                rows[4][2] = W(shadow + 0x5460);
            }
            rows[5][0] = get_ms_clock();
            rows[5][1] = W(0xd2123a0c);
            rows[5][2] = W(0xd2123a28);
            const uint32_t offsets[3] = {0x1c,0xbc,0x1bc};
            const uint32_t strides[3] = {40,16,16};
            const unsigned counts[3] = {4,5,3};
            unsigned row = 6;
            for (unsigned group = 0; group < 3; ++group)
                for (unsigned i = 0; i < counts[group]; ++i, ++row) {
                    uint32_t node = 0x3c654 + offsets[group] + strides[group]*i;
                    rows[row][0] = W(node + 8);
                    rows[row][1] = W(node + 4);
                    rows[row][2] = W(node + 12);
                }
            for (unsigned i = 0; i < 2; ++i) {
                uint32_t node = 0x3ccf0 + 0x70*i;
                uint32_t owner = W(node + 8);
                rows[18+i][0] = owner;
                if (valid(owner)) {
                    rows[18+i][1] = W(owner + 0x20);
                    rows[18+i][2] = W(owner + 0x0c);
                }
                rows[20+i][0] = W(node + 0x10);
                rows[20+i][1] = W(node + 0x14);
                rows[20+i][2] = W(node + 0x50);
            }
            rows[22][0] = W(0xd2022044);
            rows[22][1] = W(0xd20220c4);
            rows[22][2] = W(0xd2123b28);
            rows[23][1] = RECORDING_STATE;
            rows[23][2] = get_ms_clock();
        }
    }
    out[0] = 0x56530000 | next;
    memcpy(out+1, rows[next], 12);
    next = (next+1) % 24;
}
