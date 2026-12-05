/* 5D4.133: read-only dump of the Live View Bayer pack setup (no writes).
 *
 * Answers: in 1080p25 LV, what bit width does Canon's PACK32 stage use for the
 * EDMAC 8 Bayer stream (written as 16-bit words), and is it the same driver
 * param that 4K uses (BitWidth 12, channels 22/41)? This decides whether ML can
 * get packed 14-bit frames, like raw_lv_request_bpp() on other cameras, for
 * Canon's lossless encoder.
 *
 * Rows (3 words each):
 *  0: tag-check, video_mode_resolution | fps << 8, lv | recording << 8
 *  1: setup ptr at 0x18c20, pepper param ptr, valid
 *  2: pepper RawWrCh (+0x0c), InCrwRdCh (+0x10), routes count (+0x18)
 *  3: PACK32 fThrough (+0x30c), BitWidth (+0x310), DmacXMode (+0x314)
 *  4: shadow 0xd0008094, 0xd0008124, 0xd003724c (PepperPack instances)
 *  5: EDMAC 8 shadow addr, geometry (+0x10), EDMAC 22 geometry
 *  6: EDMAC 8 shadows +0xd0, +0xd8; EDMAC 22 +0xd8
 *  7: YUV setup ptr at 0x18c3c, its first word, 0
 */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;

#define ROW_TAG 0x50430000
#define ROWS 8
#define WORD(a) (*(volatile uint32_t *)(uintptr_t)(a))

static uint32_t page[ROWS][3];
static unsigned int next_row;

static int ram_ok(uint32_t a, uint32_t bytes)
{
    uint32_t c = a & ~0x40000000u;
    return c >= 0x4000 && c <= 0x20000000 - bytes && !(c & 3);
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    page[0][0] = 0x5041434b;
    page[0][1] = video_mode_resolution | video_mode_fps << 8;
    page[0][2] = lv | RECORDING_STATE << 8;

    uint32_t setup = WORD(0x18c20);
    page[1][0] = setup;
    if (ram_ok(setup, 4))
    {
        uint32_t pepper = WORD(setup | 0x40000000);
        page[1][1] = pepper;
        if (ram_ok(pepper, 0x318))
        {
            const volatile uint32_t *p = (const volatile uint32_t *)(pepper | 0x40000000);
            page[1][2] = 1;
            page[2][0] = p[3];
            page[2][1] = p[4];
            page[2][2] = p[6];
            page[3][0] = p[0x30c / 4];
            page[3][1] = p[0x310 / 4];
            page[3][2] = p[0x314 / 4];
        }
    }
    page[4][0] = shamem_read(0xd0008094);
    page[4][1] = shamem_read(0xd0008124);
    page[4][2] = shamem_read(0xd003724c);
    page[5][0] = shamem_read(0xd0026400 + 8);
    page[5][1] = shamem_read(0xd0026400 + 0x10);
    page[5][2] = shamem_read(0xd0058000 + 0x10);   /* EDMAC 22 (4K Pepper writer) */
    page[6][0] = shamem_read(0xd0026400 + 0xd0);
    page[6][1] = shamem_read(0xd0026400 + 0xd8);
    page[6][2] = shamem_read(0xd0058000 + 0xd8);
    uint32_t yuv = WORD(0x18c3c);
    page[7][0] = yuv;
    if (ram_ok(yuv, 4))
        page[7][1] = WORD(yuv | 0x40000000);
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
