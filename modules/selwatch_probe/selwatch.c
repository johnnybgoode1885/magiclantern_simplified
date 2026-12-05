/* 5D4.133: read-only watch of the Pepper routing/selector shadows the CR2 encoder setup programs
 * (QEMU: D0037010, D0037050, D0037074, D0037078, D00370D0, D00370E0, D00371F0, D00371FC) plus
 * D0037014, D0037028, sampled every 2 ms for 300 ms. Reports first value and number of changes.
 * Call 1 in normal LV (--reload-probe), call 2 after packed selector + LV restart (--probe-words only;
 * call 1 sets D+0x328 = 7, call 2 restores it). Rows: 0 {phase}, 1..10 {reg, first, changes|last<<0}. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x53570000
#define ROWS 21
static const uint32_t regs[10] = { 0x37010, 0x37014, 0x37028, 0x37050, 0x37074, 0x37078, 0x370d0, 0x370e0, 0x371f0, 0x371fc };
static uint32_t page[ROWS][3];
static unsigned int next_row;
static int phase;
static void capture(void)
{
    memset(page, 0, sizeof(page));
    const volatile uint32_t *sh = (const volatile uint32_t *)(*(volatile uint32_t *)0x41ac14b8 | 0x40000000);
    volatile uint32_t *sel = (volatile uint32_t *)(0x406a6fa0 + 0x328);
    uint32_t first[10], last[10], ch[10];
    for (int i = 0; i < 10; i++) { first[i] = last[i] = sh[regs[i] / 4]; ch[i] = 0; }
    for (int k = 0; k < 150; k++)
    {
        for (int i = 0; i < 10; i++) { uint32_t v = sh[regs[i] / 4]; if (v != last[i]) { ch[i]++; last[i] = v; } }
        msleep(2);
    }
    for (int i = 0; i < 10; i++)
    {
        page[1 + 2 * i][0] = 0xd0000000 + regs[i]; page[1 + 2 * i][1] = first[i]; page[1 + 2 * i][2] = ch[i];
        page[2 + 2 * i][0] = last[i];
    }
    page[0][1] = shamem_read(0xd003724c);
    if (phase == 0) { if (*sel == 0xffffffff) *sel = 7; phase = 1; page[0][0] = 1; }
    else { if (*sel == 7) *sel = 0xffffffff; phase = 2; page[0][0] = 2; }
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
