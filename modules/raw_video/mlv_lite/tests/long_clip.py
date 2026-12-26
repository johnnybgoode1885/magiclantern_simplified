#!/usr/bin/env python3
"""Runs the 5D4 writers' own source on the host over clips of several hours and
checks frame, audio and marker times. Usage: long_clip.py WORKDIR"""
import pathlib, re, subprocess, sys
here = pathlib.Path(__file__).resolve().parent.parent
work = pathlib.Path(sys.argv[1]); work.mkdir(parents=True, exist_ok=True)
src = (here / 'mlv_lite_5d4.c').read_text()
lj = (here / 'fhd_lj.h').read_text()

def function(text, start):
    a = text.index(start); return text[a:text.index('\n}\n', a) + 3]

(work / 'long_parts.h').write_text('\n'.join([
    function(src, 'static int skip_frame('), function(src, 'static int write_frame('),
    function(src, 'static int fhd_write_run('), function(lj, 'static int lj_write_run('),
    '#define LJ_AUD_BPS 192000', function(lj, 'static uint32_t lj_aud_limit(')]))
(work / 'long.c').write_text(r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>
#include "raw.h"
#include "mlv.h"
#define MIN(a,b) ((a)<(b)?(a):(b))
#define MAX(a,b) ((a)>(b)?(a):(b))
static uint64_t clock_us; static uint64_t get_us_clock(void) { return clock_us; }
static int raw_5d4_scene, raw_5d4_shot, raw_5d4_take;
static int get_current_shutter_reciprocal_x1000(void) { return 1; }
void mlv_fill_expo(mlv_expo_hdr_t *h, uint64_t t) {} void mlv_fill_lens(mlv_lens_hdr_t *h, uint64_t t) {}
void mlv_fill_wbal(mlv_wbal_hdr_t *h, uint64_t t) {} void mlv_fill_rtci(mlv_rtci_hdr_t *h, uint64_t t) {}
#define WB_CUSTOM 6
#define O_RDWR 2
#define FIO_OpenFile(n, f) fopen(n, "rb+")
#define FIO_CloseFile fclose
#define FIO_ReadFile(f, p, n) (int)fread(p, 1, n, f)
#define FIO_SeekSkipFile(f, o, w) fseek(f, o, w)
#define NotifyBox(...) (void)0
static void set_type(void *b, const char *t) { memcpy(b, t, 4); }
static uint64_t stamps[256]; static int landed, step;
static int FIO_WriteFile(FILE *f, const void *p, int n)
{
    for (int at = 0; at < n; at += step) stamps[landed++] = ((const mlv_vidf_hdr_t *)((const char *)p + at))->timestamp;
    return n;
}
struct output { FILE *file; uint64_t written; int ok, chunk; uint32_t frames; };
static void close_chunk(struct output *o) {} static int open_chunk(struct output *o) { return 1; }
static void cover_torn_block(FILE *f, uint64_t *p, uint32_t t) {}
#define FILE_LIMIT 0xF0000000ull
#define OUT_BLOCK 512
#define TIMING_MAX 1024
static struct timing { uint32_t tick_ms, write_us, copy_us; uint16_t pending, live; } timings[TIMING_MAX]; static int timing_count;
static uint64_t write_bytes, write_us_total; static uint32_t write_us_max;
static int out_x, out_y, raw4k_half_rate, mlv_stop_flags;
struct frame { uint32_t address, tick; int index; };
static uint64_t session_guid;
#include "clip_info.h"
#include "clip_clock.h"
#include "fhd_ring.h"
#include "fhd_lj_store.h"
static struct clip_clock clip; static struct fhd_ring fhd_ring; static int fhd_runs, fhd_run_frames;
#define FHD_STRIDE 512
#define LJ_QMAX 256
static struct lj_record lj_q[LJ_QMAX]; static uint32_t lj_qhead, lj_qtail, lj_published[LJ_QMAX];
static uint32_t lj_area_start[1], lj_area_end[1]; static int lj_nareas = 1, lj_writing, lj_verify, lj_write_count; static unsigned lj_origin_frame;
#define rp_now() 0u
#define rp_elapsed(a, b) (void)(b)
#define RP_PUSH(...) (void)0
#define lj_write_interval(a, b, c) (void)0
#define LJ_TRACE_N 4
static struct lj_batch_trace { uint32_t a, b, c, d, e; int f; } lj_batches[LJ_TRACE_N];
static int rp_on; static struct { int write_epoch, nw; } rpv, *rp = &rpv; static struct { int active; uint32_t start; } lj_wait;
#include "long_parts.h"

static uint64_t at(uint64_t first, unsigned n) { return first + n * 40000ull + ((int)(n * 7919u % 5) - 2) * (n ? 300 : 0); }
#define CHECK(x) do { if (!(x)) { printf("%s: frame %u (%.1f min), got %.3f s\n", #x, n, n / 1500., got / 1e6); return 1; } } while (0)

int main(void)
{
    uint8_t *ram = mmap((void *)0x40000000, 1 << 20, 3, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (ram == MAP_FAILED) return 2;
    const unsigned total = 6 * 3600 * 25;               /* six hours */
    static const uint64_t starts[] = { 5000000, 0xffffff00ull, 0x7fffff00ull, 0x2fffff000ull };
    for (unsigned mode = 0; mode < 5; mode++) for (int s = 0; s < 4; s++)
    {
        uint64_t first = starts[s], got = 0; unsigned n = 0, kept = 0, marks = 0;
        struct output o = { .ok = 1 };
        clock_us = first - 1000;
        clip_info_begin(); memset(&clip, 0, sizeof clip); clip.period = 40000;
        timing_count = 0; raw4k_half_rate = mode == 1; lj_qhead = lj_qtail = 0; clip_time.us = 777;
        clip_mark(first - 500);
        while (n < total)
        {
            /* the card falls up to three seconds behind now and then */
            unsigned behind = n / 500 % 4 == 3 ? 75 : 1 + n % 4, count = MIN(behind, total - n);
            clock_us = at(first, n + count - 1) + 900;
            landed = 0; step = 512;
            if (mode <= 1) for (unsigned j = 0; j < count; j++)
            {
                struct frame f = { 0x40000000 + 64, (uint32_t)at(first, n + j), 0 };
                int skip = skip_frame(f.tick, (uint32_t)first);
                got = clip_time.us; { unsigned n0 = n; n += j; CHECK(skip == (mode && (n & 1))); n = n0; }
                if (skip) continue;
                uint64_t w = 0; write_frame(0, &f, kept++, (uint32_t)first, &w, 0, 1, 0);
                got = stamps[landed - 1]; CHECK(got == at(first, n + j) - first);
            }
            else if (mode == 2)
            {
                fhd_ring_reset(&fhd_ring);
                for (unsigned j = 0; j < count; j++)
                    fhd_ring_add(&fhd_ring, 0x40000000 + 64 + j * 512, 1);
                for (unsigned j = 0; j < count; j++)
                    fhd_ring_commit(&fhd_ring, fhd_ring_claim(&fhd_ring), (uint32_t)at(first, n + j));
                fhd_write_run(&o, count, n, (uint32_t)first, 0, 1);
                for (unsigned j = 0; j < count; j++) { got = stamps[j]; CHECK(got == at(first, n + j) - first); }
            }
            else
            {
                lj_area_start[0] = 0x40000000; lj_area_end[0] = 0x40100000;
                for (unsigned j = 0; j < count; j++)
                    lj_q[(lj_qhead + j) % LJ_QMAX] = (struct lj_record){ 0x40000000 + j * 512, 0x40000020 + j * 512, 400, 0x40000200 + j * 512, n + j, (uint32_t)at(first, n + j) };
                lj_qhead += count;
                if (mode == 4)          /* the audio end looks at the newest frame first */
                {
                    got = lj_aud_limit((uint32_t)first);
                    uint64_t want = (at(first, n + count - 1) - first + 40000) * 192000 / 1000000;
                    CHECK(want >> 32 || (got + 4 >= want && got <= want + 4));
                }
                for (unsigned left = count; left; )
                {
                    int k = 0; landed = 0;
                    if (!lj_write_run(&o, lj_qtail, MIN(left, 32), (uint32_t)first, &k, 16 << 20)) return 3;
                    for (int j = 0; j < k; j++)
                    {
                        got = stamps[j]; CHECK(got == at(first, n + count - left + j) - first);
                        clip_frame(&clip, lj_q[(lj_qtail + j) % LJ_QMAX].tick);
                    }
                    lj_qtail += k; left -= k;
                }
            }
            o.written = 0;
            n += count;
            if (marks < 60 && n / (total / 60) > marks) { clip_mark(clock_us); marks++; }
        }
        if (mode == 4) { got = lj_aud_limit((uint32_t)first); CHECK(got == (uint32_t)((((at(first, total - 1) - first + 40000) * 192000 + 2000000) / 4000000) * 4)); }
        static mlv_mark_hdr_t m[MARKS_MAX];
        clock_us += 40000000;                           /* saving the rest took 40 s */
        clip_mark_blocks(m); got = m[0].timestamp;
        CHECK(got == 0 && mark_count == marks + 1);
        for (unsigned i = 1; i <= marks; i++) { got = m[i].timestamp; CHECK(got == mark_us[i] - first); }
        got = m[marks].timestamp; CHECK(got > 21000ull * 1000000);
    }
    puts("long clip: 6 h of frame, half-rate, audio and marker times passed for every writer");
    return 0;
}
''')
exe = work / 'long'
# The camera's on-disk pointer field is 32 bits, even when testing on a 64-bit host.
raw = (here.parents[2] / 'src/raw.h').read_text()
assert raw.count('void* buffer;') == 1
(work / 'raw.h').write_text(raw.replace('void* buffer;', 'uint32_t buffer;'))
subprocess.run(['clang', '-O1', '-g', '-w', '-fsanitize=undefined', '-fno-sanitize-recover', '-DCONFIG_MAGICLANTERN=0', f'-I{work}', f'-I{here}',
                f'-I{here}/../mlv_rec', f'-I{here.parents[2]}/src', str(work / 'long.c'), '-o', str(exe)], check=True)
sys.exit(subprocess.run([str(exe)]).returncode)
