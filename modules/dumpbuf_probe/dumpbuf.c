/* 5D4.133: save Canon's ch8 LV raw buffer 0x06201988 (3192 x 774 = 2,470,608 B, as written by the
 * packed-14 test) to the SD card as B:/DCIM/100EOS5D/PK14_A.MLV (name only so rawusb's --mlv-list /
 * --mlv-get can fetch it; contents are the raw buffer). Also saves the other ch8 buffer 0x3866F648
 * as PK14_B.MLV for comparison. Card write only; no engine access.
 * Rows: 0 {written A, written B, shadow ch8 addr}. */
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x44420000
#define ROWS 2
#define SIZE (3192 * 774)
static uint32_t page[ROWS][3];
static unsigned int next_row;
static int dump(const char *name, uint32_t addr)
{
    FILE *f = FIO_CreateFile(name);
    if (!f) return -1;
    int n = FIO_WriteFile(f, (void *)(addr | 0x40000000), SIZE);
    FIO_CloseFile(f);
    return n;
}
static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = dump("B:/DCIM/100EOS5D/PK14_A.MLV", 0x06201988);
    page[0][1] = dump("B:/DCIM/100EOS5D/PK14_B.MLV", 0x3866f648);
    page[0][2] = shamem_read(0xd0026408);
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
