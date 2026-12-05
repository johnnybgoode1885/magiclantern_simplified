/* 5D4.133: switch 1080p LV CAPT selector so FE20C330 programs full-FIFO sizes.
 * RAM only (P at 0x56a30 / 0x6ab6e4); restart reverts. No properties.
 *
 * Live 1080p25 LV uses selector 0x33 + D+0x328=-1 -> pair6 1824x774 16-bit.
 * FE20C330 (S): selector 0x2C = pair3 2304x1290; 0x2E = pair4 2248x1266;
 * other non-0x33 (e.g. 8) = FifoSize 2304x1290; flag from [0x1370c] (0 -> packed).
 * lv_set_raw_wp maps: PREWIN2=15->0x2C, LTKIDS=13->0x2E, HIVSHD=2->8, FIFO=5->0x22.
 *
 * Each run (1080p25 LV, idle): cycle target, set P[1] on both copies, leave D+0x328 alone.
 * After MENU twice, next run reports whether EDMAC 8 / pack2 took the new size.
 * Rows: 0 tag/mode/target_sel, 1 P A {sel,flag,W}, 2 P B / H, 3 geom/pack/addr */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x47450000
#define ROWS 4
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))

static uint32_t page[ROWS][3];
static unsigned int next_row;
static int step;

/* Prefer PREWIN2 (2304x1290), then LTKIDS (2248x1266), then HIVSHD (FifoSize). */
static const uint32_t targets[] = { 0x2c, 0x2e, 0x08 };
static const uint32_t copies[2] = { 0x56a30, 0x6ab6e4 };

static void snapshot_p(int row, uint32_t addr)
{
    volatile uint32_t *p = (volatile uint32_t *)(addr | 0x40000000);
    page[row][0] = p[1];
    page[row][1] = p[2];
    page[row][2] = p[3];
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x47454f4d;   /* GEOM */
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16 | RECORDING_STATE << 24;
    page[3][0] = shamem_read(0xd0026410);
    page[3][1] = shamem_read(0xd003724c);
    page[3][2] = shamem_read(0xd0026408);

    snapshot_p(1, copies[0]);
    volatile uint32_t *pb = (volatile uint32_t *)(copies[1] | 0x40000000);
    page[2][0] = pb[1];
    page[2][1] = pb[4];        /* height of copy B */
    page[2][2] = WORD(0x406a6fa0 + 0x328);

    if (!(lv && video_mode_resolution == 0 && video_mode_fps == 25 && RECORDING_STATE == 0))
        return;

    uint32_t sel = targets[step % 3];
    page[0][2] = sel;
    step++;

    for (int i = 0; i < 2; i++)
    {
        volatile uint32_t *p = (volatile uint32_t *)(copies[i] | 0x40000000);
        /* Only touch blocks that look like CAPT P (ch 8, sane height). */
        if (p[0] == 8 && (p[1] == 0x33 || p[1] == 0x2c || p[1] == 0x2e || p[1] == 8 ||
                          p[1] == 0x22 || p[1] == 0x0d) &&
            (p[4] == 774 || p[4] == 1290 || p[4] == 1266))
        {
            p[1] = sel;
            p[2] = 0;           /* request packed 14-bit when CAPT re-reads P */
        }
    }
    /* Also try Canon's eventproc (sets 0x56a30+4 via FE20CD52). */
    if (sel == 0x2c)
        call("lv_set_raw_wp", 15);      /* PREWIN2 */
    else if (sel == 0x2e)
        call("lv_set_raw_wp", 13);      /* LTKIDS */
    else
        call("lv_set_raw_wp", 2);       /* HIVSHD -> selector 8 */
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
