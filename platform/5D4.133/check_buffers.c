/* Host regression test. No physical memory access. */
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include "edmac_cpu.inc"

#define _module_h_
#define MODULE
#include "include/platform/edmac_geometry.h"
#undef MODULE
#undef _module_h_
#include "include/platform/photo_white.h"

static uint32_t ram[0x700000/4], tables[0x1000/4];
#define WORD(a) ram[(a)/4]
static uint32_t changing;
static uint32_t read_word(uint32_t address)
{
    if (address >= 0xfee31000 && address < 0xfee32000)
        return tables[(address - 0xfee31000)/4];
    address &= ~0x40000000u;
    assert(address < sizeof ram && !(address & 3));
    if (address == changing) return WORD(address)++;
    return WORD(address);
}
#define READ_5D4(a) read_word(a)
#include "include/platform/live_buffers.h"
#include "include/platform/port_helpers.h"

static void check_task_lookup(void)
{
    /* init.c derives the first slot from the current task's self and ID. */
    uint32_t task = WORD(0x45a4), count = WORD(0x4750);
    assert(task == 0x2e3028 && count == 119 && WORD(task+0x30) == task);
    uint32_t id = WORD(task+0x40);
    assert(id == 0x0a0d0066);
    uint32_t first = task - ((id & 0xffff) - 1) * 0x54;
    int index = task_5d4_index(id, count);
    assert(index == 101 && task_5d4_index(102, count) == index);
    uint32_t found = first + index * 0x54;
    assert(WORD(found+0x40) == id);
    assert(!strcmp((char *)ram + WORD(found+0x24), "run_test"));
    assert(!strcmp((char *)ram + WORD(found+0x54+0x24), "console_task"));
    assert(task_5d4_index(0, count) == -1 && task_5d4_index(120, count) == -1);
    assert(task_5d4_index(1, count) == 0 && task_5d4_index(119, count) == 118);
    assert(task_5d4_matches(102, id, 1) && task_5d4_matches(id, id, 1));
    assert(!task_5d4_matches(id + 65536, id, 1));
    assert(task_5d4_matches(id + 65536, id, 0));
}

static void check_timing(void)
{
    unsigned line, frame;
    assert(timing_5d4_read(&line, &frame) && line == 1210 && frame == 1652);
    WORD(0x12f74)++;
    assert(timing_5d4_read(&line, &frame) && frame == 1653);
    WORD(0x12f74)++;
    assert(!timing_5d4_read(&line, &frame));
    WORD(0x21a54) = 6;
    WORD(0x47bf0) = 555;
    WORD(0x12f74) = 556;
    assert(!timing_5d4_read(&line, &frame));
    WORD(0x47bf4) = 900;
    assert(timing_5d4_read(&line, &frame) && line == 900 && frame == 556);
    changing = 0x21a54;
    assert(!timing_5d4_read(&line, &frame));
    changing = 0;
    WORD(0x21a54) = 8;
    assert(!timing_5d4_read(&line, &frame));
}

static void check_adapters(void)
{
    uint32_t mgr = WORD(0x6668);
    assert(mgr == 0x614dac && WORD(mgr) == 0xfe3b9c48 && !focus_5d4_locked());
    WORD(mgr+0xfa0) = 1;
    assert(focus_5d4_locked());
    WORD(mgr+0xfa0) = 2;
    assert(!focus_5d4_locked());
    WORD(mgr+0xfa0) = 1;
    changing = 0x6668;
    assert(!focus_5d4_locked());
    changing = 0;
    WORD(0x6668) = 0;
    assert(!focus_5d4_locked());

    uint8_t af[84] = {0};
    assert(af_5d4_choice(af, 82) == 0);
    af[10] = 2;
    assert(af_5d4_choice(af, 84) == 2 && af_5d4_choice(af, 81) < 0);
    af[10] = 3;
    assert(af_5d4_choice(af, 82) < 0 && af_5d4_choice(NULL, 84) < 0);

    assert(engio_5d4_single(WORD(0x12fe4), WORD(0x12fe8)));
    assert(engio_5d4_single(0xd0007048, 4));
    assert(!engio_5d4_single(0xd0007048, 1));
    assert(!engio_5d4_single(0xd0006008, 1));
    assert(!engio_5d4_single(0xffffffff, 1));
    struct edmac_info g = {.xb=4096, .yb=1079, .off1b=64};
    assert(edmac_5d4_valid(0xf05, 0x40000000, 0x41000000, &g));
    assert(!edmac_5d4_valid(0xf05, 0x40001000, 0x41000000, &g));
    assert(!edmac_5d4_valid(0x40000, 0, 0x41000000, &g));
    assert(!edmac_5d4_valid(0, 0x20001000, 0x41000000, &g));
    assert(!edmac_5d4_valid(0, 0, 0x7ffffff0, &g));
    g.xb = 17;
    assert(!edmac_5d4_valid(0, 0, 0x41000000, &g));
    g = (struct edmac_info){.xa=32,.xb=16,.xn=2,.yn=1,.ya=1,.yb=2,
                           .off1a=-64,.off1b=16,.off2a=8,.off2b=-16,.off3=4};
    assert(edmac_5d4_valid(0xf05, 0, 0x41000000, &g));
    assert(!edmac_5d4_valid(0, 0, 0x41000000, &g));
    assert(!edmac_5d4_valid(0xf05, 0, 0x40010000, &g));
    g.off1a = 0x40000;
    assert(!edmac_5d4_valid(0xf05, 0, 0x41000000, &g));
    g = (struct edmac_info){.xa=65534,.xb=65534,.xn=8191,.yn=4095,
                            .ya=32767,.yb=32767,.off1a=262142,.off1b=262142};
    assert(!edmac_5d4_valid(0xf05, 0, 0x41000000, &g));

    uint8_t mbr[512] = {0};
    uint8_t entry[16] = {0x80,1,0xc2,0x12,0x07,7,0xff,0x99,0,8,0,0,0x11,0x22,0x33,0x44};
    memcpy(mbr+446, entry, sizeof entry);
    struct partition_table part;
    partition_5d4_decode(mbr+446, &part);
    assert(part.start_cylinder_sector == 0x12c2 && part.end_cylinder_sector == 0x99ff);
    assert(part.sectors_before_partition == 2048 && part.sectors_in_partition == 0x44332211);

    uint32_t pairs[1004] = {0xd0007004, 0xffffffff, 0xd0006008, 0x04b904b9, 0xffffffff};
    assert(engio_5d4_count(pairs) == 2 && engio_5d4_count(NULL) == -1);
    pairs[2] = 0xc0f06008;
    assert(engio_5d4_count(pairs) == -1);
    pairs[2] = 0xd0006009;
    assert(engio_5d4_count(pairs) == -1);
    for (int i = 0; i <= 500; i++) pairs[2*i] = 0xd0006008;
    pairs[1002] = 0xffffffff;
    assert(engio_5d4_count(pairs) == -1);
    pairs[1000] = 0xffffffff;
    assert(engio_5d4_count(pairs) == 500);
}

static void read_done(void *ctx) { assert(*(int *)ctx == 0); *(int *)ctx = 1; }
static void write_done(void *ctx) { assert(*(int *)ctx == 1); *(int *)ctx = 2; }

static int clip;
static int sample(int x, int y)
{
    if (clip < 0) return 14000;
    if (x == 16 && y == 16) return 16383;
    int scene = 2048 + 22*x;
    return clip && x > 500 ? clip : scene;
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    assert(photo_white_5d4(640,480,16200,sample) == 16200);
    clip = -1;
    assert(photo_white_5d4(640,480,16200,sample) == 16200);
    clip = 15000;
    assert(photo_white_5d4(640,480,16200,sample) == clip);
    clip = 16383;
    assert(photo_white_5d4(640,480,16200,sample) == clip);
    FILE *dump = fopen(argv[1], "rb");
    assert(dump && fread(ram, sizeof ram, 1, dump) == 1);
    fclose(dump);
    dump = fopen(argv[2], "rb");
    assert(dump && !fseek(dump, 0xe31000, SEEK_SET));
    assert(fread(tables, sizeof tables, 1, dump) == 1);
    fclose(dump);
    uint32_t descriptor = WORD(0x1367c) & ~0x40000000u;
    assert(WORD(0x13710) == 0x10001);
    for (unsigned i = 0; i < 3; i++)
    {
        uint32_t entry = WORD(descriptor+116+24*i);
        uint32_t reg = read_word(entry), value = read_word(entry+4);
        assert(raw_mode_5d4_pair(reg, value));
        assert(!raw_mode_5d4_pair(reg, value ^ 1));
        WORD(0x13710)++;
        assert(!raw_mode_5d4_pair(reg, value));
        WORD(0x13710)--;
    }
    check_task_lookup();
    check_timing();
    check_adapters();
    puts("DryOS task lookup, TG timing, ENGIO list checks and MBR decoding passed");
    assert(imac_5d4_completed(0) == 0x418d0800);
    assert(!imac_5d4_completed(3) && !imac_5d4_completed(1));
    WORD(0x3c934+20) = 475;
    assert(imac_5d4_completed(3) == 0x418d0800);
    WORD(0x3c934+4) = 0x1000000;
    assert(!imac_5d4_completed(3));

    memset(ram, 0, sizeof ram);
    struct movie_5d4_stats stats;
    uint32_t e = 0x100000, m = 0x101000;
    WORD(0xef28) = e;
    assert(!movie_5d4_read(&stats));
    WORD(e+0x1a0) = 0xfe5e121b;
    WORD(e+0x1a4) = m;
    WORD(m+0x80) = 1;
    WORD(m+0x1030) = 17;
    WORD(m+0x1034) = 2;
    WORD(m+0x20f0) = 240;
    WORD(m+0x2498) = 20;
    WORD(m+0x249c) = 32;
    assert(movie_5d4_read(&stats) && stats.usage == 32);
    assert(stats.file_index == 1 && stats.frames == 240 && stats.bytes == 0x200000011ULL);
    WORD(m+0x21d4) = 6;
    assert(movie_5d4_read(&stats) && stats.usage == 60);
    WORD(m+0x21e0) = 7;
    assert(!movie_5d4_read(&stats));
    WORD(m+0x2494) = 1;
    assert(movie_5d4_read(&stats) && stats.usage == 100);
    changing = m+0x1034;
    assert(!movie_5d4_read(&stats));
    changing = e+0x1a4;
    assert(!movie_5d4_read(&stats));
    changing = 0;
    WORD(e+0x1a4) = m;
    WORD(m+0x80) = 500;
    assert(!movie_5d4_read(&stats));

    char src[] = "abcdEFGHijkl", dst[15];
    int order = 0;
    assert(edmac_memset(dst, '.', sizeof dst) == dst);
    assert(edmac_copy_rectangle_cbr_start(dst,src,4,1,1,5,2,1,2,2,
                                         read_done,write_done,&order) == dst);
    assert(order == 2 && !memcmp(dst, ".......FG...jk.", 15));
    assert(!edmac_copy_rectangle_cbr_start(dst,src,4,3,0,5,0,0,2,1,
                                          read_done,write_done,&order));
    assert(!edmac_copy_rectangle(dst,src,4,0,-1,2,1));
    assert(!edmac_copy_rectangle(dst,(void *)((uintptr_t)-2),4,0,0,4,1));
    assert(edmac_copy_rectangle_start(dst,src,4,1,0,2,3) == dst);
    assert(!memcmp(dst,"bcFGjk",6));
    assert(edmac_copy_rectangle_adv_start(src,src,4,0,0,4,0,1,3,2) == src);
    assert(!memcmp(src,"abcdabcHEFGl",12));
    assert(edmac_memcpy_start(dst,src,12) == dst && !memcmp(dst,src,12));
    puts("Imac RAM snapshot, simulated movie counters and CPU copies passed");
}
