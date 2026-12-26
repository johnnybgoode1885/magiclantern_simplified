#!/usr/bin/env python3
"""Builds the 5D4 clip writer's own source on the host, records small clips
and checks them. Usage: clip_info.py WORKDIR"""
import pathlib, re, struct, subprocess, sys
here = pathlib.Path(__file__).resolve().parent.parent
work = pathlib.Path(sys.argv[1]); work.mkdir(parents=True, exist_ok=True)
src = (here / 'mlv_lite_5d4.c').read_text()
mlv = (here / '../mlv_rec/mlv.c').read_text()

def between(text, first, last):
    a = text.index(first); return text[a:text.index(last, a)]

writer = between(src, '#include "clip_info.h"', '/* The frame\'s VIDF header occupies')
output = between(src, 'struct output {', '/* Crop, then write one frame')
fills = between(mlv, 'void mlv_fill_lens', 'void mlv_fill_styl') + between(mlv, 'void mlv_fill_expo', '/*\n- contains camera')
fills += between(mlv, 'void mlv_set_type', 'int mlv_write_vers_blocks')
(work / 'parts.h').write_text(writer + output)
(work / 'fills.h').write_text(fills)
(work / 'main.c').write_text(r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <unistd.h>
#include <time.h>
#define O_RDWR 02
#include "raw.h"
#include "mlv.h"
#define WB_CUSTOM 6
#define SENSOR_WIDTH 6720
#define FHD_SAMPLING_X 3
static struct { int focal_len, focus_dist, aperture, IS, lens_id, iso, iso_auto, iso_analog_raw, iso_digital_ev,
    wb_mode, kelvin, WBGain_R, WBGain_G, WBGain_B, wbs_gm, wbs_ba; uint64_t lens_serial; char name[32]; }
    lens_info = {85, 1500, 14, 0, 0x99, 400, 0, 88, 0, 9, 5600, 1024, 1024, 1024, 0, 0, 0x1234, "EF85mm f/1.4L IS USM"};
static int af_mode, camera_model_id = 0x349, get_shutter = 50000; static char camera_model[32] = "Canon EOS 5D Mark IV";
static int get_current_shutter_reciprocal_x1000(void) { return get_shutter; }
static uint64_t clock_us = 1000000; static uint64_t get_us_clock(void) { return clock_us; }
static void LoadCalendarFromRTC(struct tm *t) { t->tm_hour = 20; t->tm_min = 5; t->tm_mday = 23; t->tm_mon = 11; t->tm_year = 126; }
static int budget = 1 << 30;     /* bytes the card still takes */
static int writes;
static FILE *FIO_CreateFile(const char *n) { return fopen(n, "wb+"); }
static FILE *FIO_OpenFile(const char *n, int f) { (void)f; return fopen(n, "rb+"); }
static void FIO_CloseFile(FILE *f) { fclose(f); }
static int64_t FIO_SeekSkipFile(FILE *f, int64_t o, int w) { fseek(f, o, w); return ftell(f); }
static int FIO_ReadFile(FILE *f, void *p, int n) { return fread(p, 1, n, f); }
static int FIO_WriteFile(FILE *f, const void *p, int n) { writes++; if (n > budget) { n = budget; budget = 1 << 30; } else budget -= n; return fwrite(p, 1, n, f); }
static int FIO_RemoveFile(const char *n) { return unlink(n); }
#define NotifyBox(ms, ...) printf(__VA_ARGS__)
#define SECTOR_ALIGN(n) (((n) + 511u) & ~511u)
#define OUT_PITCH (out_width * out_bpp / 8)
#define OUT_BYTES (OUT_PITCH * out_height)
#define OUT_BLOCK SECTOR_ALIGN(32u + (uint32_t)OUT_BYTES)
static int out_width = 64, out_height = 32, out_x, out_y, out_bpp = 14, out_black = 2048, out_white = 16383;
static uint32_t out_cfa = 0x02010100; static int out_rawc_y = 3, out_lj92, out_audio_ch, raw4k_half_rate, fps_nom = 25000, mlv_stop_flags;
static uint64_t session_guid = 0x1122334455667788ull; struct raw_info raw_info;
static int raw_5d4_scene = 12, raw_5d4_shot = 3, raw_5d4_take = 4;
static void set_type(void *b, const char *t) { memcpy(b, t, 4); }
#include "fills.h"
#include "fhd_lj_decisions.h"
#include "parts.h"
#define O_RDONLY 0
static int review_ready(void) { return 1; }
#include "lj_catalog.h"

static void frame(struct output *o, unsigned n, uint32_t stamp)
{
    uint8_t *b = calloc(1, OUT_BLOCK); mlv_vidf_hdr_t *v = (void *)b;
    set_type(v, "VIDF"); v->blockSize = OUT_BLOCK; v->timestamp = stamp; v->frameNumber = n;
    memset(b + sizeof *v, n + 1, OUT_BYTES);
    if (FIO_WriteFile(o->file, b, OUT_BLOCK) != (int)OUT_BLOCK) o->ok = 0; else { o->written += OUT_BLOCK; o->frames++; }
    free(b);
}

int main(int argc, char **argv)
{
    if (argc == 3)      /* the camera's own clip browser */
    {
        struct clip_meta m;
        if (!clip_meta_read(argv[2], &m)) return 4;
        printf("%u %u %u\n", m.header, m.frames, m.chunks);
        return 0;
    }
    if (atoi(argv[8])) { out_lj92 = 1; out_width = 360; out_height = 4; }
    out_audio_ch = atoi(argv[2]); out_rawc_y = atoi(argv[3]); lens_info.wb_mode = atoi(argv[4]);
    if (lens_info.wb_mode == 6) lens_info.WBGain_R = 0;
    int marks = atoi(argv[5]), full = atoi(argv[6]);
    struct output o = {0}; int failures = 0;
    snprintf(o.base, sizeof o.base, "%s", argv[1]);
    clip_info_begin();
    if (!open_chunk(&o)) return 1;
    uint64_t first = 0xfffffff0u;               /* the clock wraps inside the clip */
    for (int i = 0; i < 3; i++) frame(&o, i, clip_time_us(first + i * 40000, first));
    for (int i = 0; i < marks; i++) clip_mark(first + (i ? i * 20000 : -500));
    lens_info.iso = 1600;                       /* must not leak into the start values */
    close_chunk(&o); o.chunk++; if (!open_chunk(&o)) return 1;
    frame(&o, 3, clip_time_us(first + 120000, first)); clock_us = first + 160000;
    int before = writes;
    if (full) budget = full;
    finish_uncompressed(&o, &failures);
    clip_info_done(o.base, 4, header_blocks_bytes());
    budget = 1 << 30;
    printf("failures %d next take %d header %d osd '%s' mark writes %d lost %u\n", failures, raw_5d4_take,
           header_bytes(), clip_marks_osd(), writes - before, mark_lost);
    slate_last.guid ^= 1;
    if (slate_set_good(1)) return 4;
    slate_last.guid ^= 1;
    if (atoi(argv[7])) { if (!slate_set_good(1)) return 2; }
    snprintf(slate_last.name, 64, "%s", "nothere"); if (slate_set_good(0)) return 3;
    return 0;
}
''')
root = here.parents[2]
exe = work / 'clip'
# The camera's on-disk pointer field is 32 bits, even when testing on a 64-bit host.
raw = (root / 'src/raw.h').read_text()
assert raw.count('void* buffer;') == 1
(work / 'raw.h').write_text(raw.replace('void* buffer;', 'uint32_t buffer;'))
subprocess.run(['clang', '-g', '-w', '-fsanitize=address,undefined', '-DCONFIG_MAGICLANTERN=0', f'-I{work}', f'-I{here}',
                f'-I{here}/../mlv_rec', f'-I{root}/src', str(work / 'main.c'), '-o', str(exe)], check=True)

def blocks(path):
    data = path.read_bytes(); at = 0; out = []
    while at < len(data):
        kind, size = data[at:at+4], struct.unpack_from('<I', data, at+4)[0]
        assert 16 <= size <= len(data) - at, (path, at, kind, size)
        out.append((kind.decode(), at, data[at:at+size])); at += size
    return out

for audio, rawc, wb, marks, good, lj in [(0, 0, 9, 0, 0, 0), (0, 4, 0, 1, 1, 0), (2, 3, 6, 5, 1, 0),
                                         (2, 3, 9, 3, 1, 1), (1, 3, 9, 70, 0, 1), (0, 3, 6, 3, 1, 1)]:
    name = work / f'A{audio}{rawc}{wb}.MLV'
    r = subprocess.run([str(exe), name, *map(str, (audio, rawc, wb, marks, 0, good, lj))], check=True, capture_output=True, text=True)
    assert 'failures 0 next take 5' in r.stdout, r.stdout
    pieces = [blocks(name), blocks(name.with_suffix('.M00'))]
    for i, p in enumerate(pieces):
        by = {k: d for k, _, d in p}
        kinds = [k for k, _, _ in p]
        first = next(at for k, at, _ in p if k == 'VIDF')
        if lj:
            old = work / ('OLD.MLV' if not i else 'OLD.M00')
            data = (name if not i else name.with_suffix('.M00')).read_bytes()
            rtci = next(at for k, at, _ in p if k == 'RTCI')
            old.write_bytes(data[:rtci] + data[rtci+352:])
        else:
            assert first % 512 == 0
        if audio:
            assert struct.unpack_from('<HHIIHH',by['WAVI'],16)==(1,audio,48000,96000*audio,2*audio,16)
        assert by['MLVI'][24:28] == struct.pack('<HH', i, 2)
        assert struct.unpack_from('<I', by['EXPO'], 20)[0] == 400
        assert struct.unpack_from('<Q', by['EXPO'], 32)[0] == 20000
        assert struct.unpack_from('<HHH', by['LENS'], 16) == (85, 1500, 140) and by['LENS'][32:52] == b'EF85mm f/1.4L IS USM'
        assert ('WBAL' in by) == (wb != 6)
        assert struct.unpack_from('<6H', by['RTCI'], 16)[1:] == (5, 20, 23, 11, 126)
        text = by['INFO'][16:].rstrip(b'\0').decode()
        assert text == 'Scene 12, shot 3, take 4' + (', good' if good and not i else ''), text
        m = [struct.unpack_from('<QI', d, 8) for k, _, d in p if k == 'MARK']
        n = min(marks, 64)
        assert m == ([(k * 20000, k + 1) for k in range(n)] if i else []), m
        assert kinds.count('VIDF') == (1 if i else 3) == struct.unpack_from('<I', by['MLVI'], 36)[0]
    if lj:      # new and old clips both open, frames start where the browser looks
        for path, gone in ((name, 0), (work / 'OLD.MLV', 352)):
            r = subprocess.run([str(exe), 'read', path], check=True, capture_output=True, text=True)
            assert r.stdout.split() == [str(first - gone), '4', '2'], r.stdout
        if audio==2:
            split=name.with_suffix('.M00')
            raw=bytearray(split.read_bytes())
            offset=next(at for k,at,_ in pieces[1] if k=='WAVI')
            struct.pack_into('<HHIIHH',raw,offset+16,1,1,48000,96000,2,16)
            split.write_bytes(raw)
            assert subprocess.run([str(exe),'read',name]).returncode==4
# The card fills while markers are written: the file must still walk cleanly.
for left in (0, 1, 21, 99):
    name = work / f'F{left}.MLV'
    r = subprocess.run([str(exe), name, '0', '4', '9', '5', str(left or 1), '0', '0'], capture_output=True, text=True, check=True)
    assert 'failures 1' in r.stdout, r.stdout
    blocks(name.with_suffix('.M00'))
print('clip info: layouts, clip browser, markers across a clock wrap, good take and split files passed')
