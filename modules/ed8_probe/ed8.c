/* 5D4.133: read-only EDMAC 8 activity sample (shadow addr, live pointer every 3 ms, 120 samples). */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x45380000
#define ROWS 41
static uint32_t page[ROWS][3];
static unsigned int next_row;
static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = shamem_read(0xd0026408);
    page[0][1] = shamem_read(0xd0026410);
    page[0][2] = (uint32_t)get_ms_clock();
    for (int i = 0; i < 120; i++)
    {
        page[1 + i / 3][i % 3] = *(volatile uint32_t *)0xd0026408;
        msleep(3);
    }
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row)
        capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS)
        next_row = 0;
}
