/* 5D4.133: capture the message payload of Omar's LvCapDevPathState handler FE95A7FC (the capture
 * setup that builds CAPT's P), RAM-only. Omar runs from its RAM copy; the handler pointer lives in
 * the state table at RAM 0x01D1C3F4 (ROM FEAD6A68) = 0x01BA0189.
 * Run 1 (table holds the original): copy a 56-byte Thumb stub into a leaked heap block, point it at a
 *   uncached log buffer and the original handler, write the stub address into the table entry.
 *   The stub logs r0, r1 and 0x200 bytes at r1 on the FIRST call only, then jumps to the original.
 * Run 2 (table holds our stub, magic checked): report the log and restore the original pointer.
 * Restart also reverts everything (the stub stays as leaked heap memory). Requires operator approval.
 * Rows: 0 tag/state/table entry, 1 stub/log/count, 2 r0/r1, 3.. payload words (126 words max). */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
extern void dcache_clean(uint32_t addr, uint32_t size);
extern void icache_invalidate(uint32_t addr, uint32_t size);
#define ROW_TAG 0x4f480000
#define ROWS 45
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define TABLE_ENTRY 0x41d1c3f4      /* uncached alias of 0x01D1C3F4 */
#define ORIGINAL 0x01ba0189
#define MAGIC 0x484f4f4b
static const uint8_t stub_bin[56] = {
  0x1f, 0xb5, 0x0a, 0x4a, 0x93, 0x68, 0x01, 0x33, 0x93, 0x60, 0x01, 0x2b,
  0x09, 0xd1, 0x10, 0x60, 0x51, 0x60, 0x10, 0x32, 0x80, 0x23, 0x51, 0xf8,
  0x04, 0x4b, 0x42, 0xf8, 0x04, 0x4b, 0x01, 0x3b, 0xf9, 0xd1, 0xbd, 0xe8,
  0x1f, 0x40, 0xdf, 0xf8, 0x08, 0xf0, 0x00, 0xbf, 0x11, 0x11, 0x11, 0x11,
  0x22, 0x22, 0x22, 0x22, 0x4b, 0x4f, 0x4f, 0x48 };
static uint32_t page[ROWS][3];
static unsigned int next_row;
static void capture(void)
{
    memset(page, 0, sizeof(page));
    uint32_t entry = W(TABLE_ENTRY);
    page[0][0] = 0x4f4d484b;
    page[0][1] = video_mode_resolution | video_mode_fps << 8 | lv << 16 | RECORDING_STATE << 24;
    page[0][2] = entry;
    if (entry == ORIGINAL)
    {
        /* install */
        if (!(lv && is_movie_mode() && RECORDING_STATE == 0)) { page[1][2] = 0xe1; return; }
        uint8_t *mem = malloc(0x400);                 /* leaked on purpose */
        if (!mem) { page[1][2] = 0xe2; return; }
        uint32_t stub = ((uint32_t)mem + 7) & ~7u;
        uint32_t log = (stub + 0x40) | 0x40000000;   /* uncached alias for Omar's writes */
        memcpy((void *)stub, stub_bin, sizeof(stub_bin));
        W(stub + 0x2c) = log;
        W(stub + 0x30) = ORIGINAL;
        memset((void *)log, 0, 0x220);
        dcache_clean(stub, 0x40);
        icache_invalidate(stub, 0x40);
        W(TABLE_ENTRY) = stub | 1;
        page[1][0] = stub; page[1][1] = log; page[1][2] = 1;      /* installed */
        return;
    }
    uint32_t stub = entry & ~1u;
    if ((stub & 3) || stub < 0x4000 || stub > 0x20000000 || W(stub + 0x34) != MAGIC || W(stub + 0x30) != ORIGINAL)
        { page[1][2] = 0xe3; return; }               /* not ours: leave it */
    uint32_t log = W(stub + 0x2c);
    page[1][0] = stub; page[1][1] = log; page[1][2] = 2;          /* report + restore */
    page[2][0] = W(log + 0); page[2][1] = W(log + 4); page[2][2] = W(log + 8);
    for (int i = 0; i < 126; i++)
        page[3 + i / 3][i % 3] = W(log + 16 + 4 * i);
    W(TABLE_ENTRY) = ORIGINAL;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row) capture();
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
