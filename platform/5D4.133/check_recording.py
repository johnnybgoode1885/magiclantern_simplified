"""Host regression tests of the current LJ92 allocator, publication and Lua property queue."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

modules = Path(__file__).resolve().parents[2] / 'modules'


def run(program):
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / 'test'
        cmd = [os.environ.get('CC', 'cc'), '-std=c11', '-Wall', '-Werror', '-O2']
        if os.environ.get('SANITIZE'):
            cmd += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        subprocess.run(cmd + ['-x', 'c', '-', '-o', exe], input=program, text=True, check=True)
        subprocess.run([exe], check=True)


def recorder_stack():
    folder = modules / 'raw_video/mlv_lite'
    source = (folder / 'mlv_lite_5d4.c').read_text()
    restart = (folder / 'recorder_restart.h').read_text()
    size = re.search(r'#define RAW4K_STACK_BYTES (\w+)', source)
    assert size and int(size[1], 0) >= 8192
    for text, entry in ((source, 'raw4k_task'), (restart, 'restart_worker')):
        calls = re.findall(r'task_create\("raw4k_task",\s*[^,]+,\s*([^,]+),\s*(\w+)', text)
        assert calls == [('RAW4K_STACK_BYTES', entry)], calls


def movie_button():
    # The real camera-side start, stop and clip lookup, driven by a simulated
    # record button, clock and card for Canon's recorder and for ML RAW.
    folder = modules / 'mcp_usb'
    ml = (folder / 'platform_ml.c').read_text()
    code = ml[ml.index('static int video_file_before'):ml.index('/* Mirrors imac_preview()')]
    lock = code.index('static int movie_ui_locked(void)')
    code = code[:lock] + code[code.index('static int movie_since('):]
    run('#pragma GCC diagnostic ignored "-Wstringop-truncation"\n'
        '#define _GNU_SOURCE\n#define MCP_HOST\n#include <assert.h>\n#include <time.h>\n'
        f'#include "{folder / "movie_rec.c"}"\n' + """
enum { NONE, CANON, RAW };
static int now = 100000, raw_on, raw_card, running, wanted, presses, proxy, menu;
static int lock_ms, locked_until; /* Canon holds its UI lock while it stops */
static int start_at, ignore, warm = 1000, drain, end_at, old_mlite;
static int video_mode_resolution, video_mode_fps = 25, split_on;
static unsigned generation;
static char finished[32];
static unsigned receipt(char *out, unsigned cap) {
    if (out && cap) snprintf(out, cap, "%s", finished);
    return generation;
}
static struct card_info { int file_number; const char *drive_letter; int folder_number; } card = { 100, "B", 100 };
static char files[32][64];
static int nfiles;
#define RECORDING (running != NONE)
#define RECORDING_H264 (running == CANON)
#define RECORDING_RAW (running == RAW)
static struct card_info *get_card(int id) { return id == 1 ? &card : NULL; }
static const char *get_dcim_dir_suffix(void) { return "EOS5D"; }
static const char *get_dcim_dir(void) { return "B:/DCIM/100EOS5D"; }
static int menu_get_value_from_script(const char *m,const char *e) {
    assert(!strcmp(m,"RAW video") && !strcmp(e,"Canon video"));
    return proxy;
}
static int get_config_var(const char *k) {
    if (!strcmp(k,"raw.5d4.lossless")) return 0;
    if (!strcmp(k, "raw.video.enabled")) return raw_on;
    if (!strcmp(k, "raw4k2c.enabled")) return split_on;
    assert(!strcmp(k, "raw.5d4.card"));
    return raw_card;
}
static void LoadCalendarFromRTC(struct tm *t) {
    int s = 86390 + (now - 100000) / 1000;
    memset(t, 0, sizeof(*t));
    t->tm_hour = s / 3600 % 24; t->tm_min = s / 60 % 60; t->tm_sec = s % 60;
}
static int file_size32(const char *path, uint32_t *size) {
    for (int i = 0; i < nfiles; i++) if (!strcmp(files[i], path)) { *size = 1; return 0; }
    return -1;
}
static void create(const char *name) { assert(nfiles < 32); snprintf(files[nfiles++], 64, "%s/%s", get_dcim_dir(), name); }
static int dcim_logical_file(const char *dcim, const char *pre, int n, const char *const *ext, char *out, int cap) {
    char path[64]; uint32_t size; (void)ext;
    snprintf(path, sizeof(path), "%s/%s%04d.MOV", dcim, pre, n);
    if (file_size32(path, &size)) return -1;
    snprintf(out, cap, "%s", path + 2);
    return 0;
}
static int dcim_numbered_file(const char *dcim, int n, const char *const *ext, char *out, int cap) { (void)n; (void)ext; (void)out; (void)cap; return -1; }
int plat_now_ms(void) { return now; }
const char *plat_video_block_reason(void) { return menu ? "ML menu is open" : now < locked_until ? "Canon UI lock is held" : 0; }
static void ml_notify_cbr(const char *event, void *data) {
    unsigned *r = data;
    assert(!strcmp(event, "5d4_raw_test") && r[0] == 32);
    if (old_mlite) return;
    r[1] = 1; r[6] = wanted;
}
static void raw_file(void) {
    struct tm t; char name[24], path[64]; uint32_t size;
    LoadCalendarFromRTC(&t);
    for (int n = 0; ; n++) {
        snprintf(name, sizeof(name), "R%02d%02d%02d%.1s.MLV", t.tm_hour, t.tm_min, t.tm_sec, n ? &"ABCDEFGH"[n - 1] : "");
        snprintf(path, sizeof(path), "%s/%s", get_dcim_dir(), name);
        if (file_size32(path, &size)) { create(name); return; }
    }
}
static void fake_simple_button(int button) {
    assert(button == 0x1E && !menu);
    presses++;
    if (ignore) { ignore--; return; }
    if (running == CANON && lock_ms) { locked_until = now + lock_ms; end_at = locked_until; }
    else if (running == CANON) { char n[24]; running = NONE; snprintf(n, sizeof(n), "IMG_%04d.MOV", ++card.file_number); create(n); }
    else if (running == RAW) { if (wanted) { wanted = 0; end_at = now + drain; } }
    else start_at = now + warm;
}
static void msleep(int ms) {
    now += ms;
    if (start_at && now >= start_at) {
        start_at = 0;
        if (split_on) { generation++; finished[0] = 0; running = RAW; wanted = 1; }
        else if (raw_on && !proxy) { running = RAW; wanted = 1; raw_file(); } else running = CANON;
    }
    if (end_at && now >= end_at) { end_at = 0; running = NONE; }
}
""" + code + """
static void fresh(void) { assert(!running); presses = 0; now += 60000; }
static void clip_is(const char *want) {
    char clip[96];
    plat_last_clip(clip, sizeof(clip));
    if (strcmp(clip, want)) { fprintf(stderr, "clip '%s', expected '%s'\\n", clip, want); assert(0); }
}
int main(void) {
    char want[96];
    /* Canon: one press each way, named by the file counter. */
    assert(!plat_video_backend_block(CANON) && plat_video_backend_block(RAW));
    assert(!plat_video_start() && plat_video_recorder() == MOVIE_REC_CANON && presses == 1);
    assert(!plat_video_stop() && presses == 2);
    clip_is("/DCIM/100EOS5D/IMG_0101.MOV");
    assert(!strcmp(plat_clip_volume("/DCIM/100EOS5D/IMG_0101.MOV"), "sd"));
    /* Canon locks its UI while it stops: wait for it, without a second press. */
    fresh(); assert(!plat_video_start()); lock_ms = 900;
    assert(!plat_video_stop() && presses == 2 && !running);
    /* A lock that outlasts the retry time still gets no second press. */
    fresh(); assert(!plat_video_start()); lock_ms = 4000;
    assert(plat_video_stop() < 0 && presses == 2 && running);
    msleep(4000); assert(!plat_video_stop() && presses == 2);
    lock_ms = 0;
    /* A menu opened before the stop: refused without a press. */
    fresh(); assert(!plat_video_start()); menu = 1;
    assert(plat_video_stop() < 0 && presses == 1); menu = 0;
    assert(!plat_video_stop() && presses == 2);
    /* A lost stop press is repeated once, never twice. */
    fresh(); assert(!plat_video_start()); ignore = 1;
    assert(!plat_video_stop() && presses == 3);
    fresh(); assert(!plat_video_start()); ignore = 9;
    assert(plat_video_stop() < 0 && presses == 3 && !plat_video_saving());
    assert(plat_video_stop() < 0 && presses == 3);
    ignore = 0; running = NONE; movie_posts = 0;

    /* ML RAW across midnight. An old clip already has the first name. */
    raw_card = 1; raw_on = 1; now = 108000; locked_until = 0; presses = 0; warm = 1500;
    assert(plat_video_backend_block(CANON) && !plat_video_backend_block(RAW));
    video_mode_fps = 24; assert(plat_video_backend_block(RAW)); video_mode_fps = 25;
    raw_card = 0; assert(plat_video_backend_block(RAW)); raw_card = 1;
    create("R235959.MLV"); create("R000000.MLV"); create("R000002.MLV");
    assert(!plat_video_start() && plat_video_recorder() == MOVIE_REC_RAW && presses == 1);
    drain = 3000;
    assert(!plat_video_stop() && presses == 2); /* saving outlasts the 2.5 s retry */
    snprintf(want, sizeof(want), "%s", files[nfiles - 1] + 2);
    assert(strstr(want, "MLV"));
    clip_is(want);
    /* A long save: stopped, still saving, no further press. */
    fresh(); assert(!plat_video_start()); drain = 12000;
    assert(plat_video_stop() < 0 && plat_video_saving() && presses == 2);
    int before = now;
    assert(plat_video_stop() < 0 && now == before && presses == 2); /* answers at once */
    msleep(12000);
    assert(!plat_video_stop() && presses == 2 && !running);
    snprintf(want, sizeof(want), "%s", files[nfiles - 1] + 2);
    clip_is(want);
    /* A lost RAW stop press is repeated once if the recorder says so. */
    fresh(); assert(!plat_video_start()); ignore = 1; drain = 0;
    assert(!plat_video_stop() && presses == 3);
    /* A recorder without the status query never gets a second press. */
    fresh(); assert(!plat_video_start()); old_mlite = 1; drain = 3000;
    assert(!plat_video_stop() && presses == 2);
    old_mlite = 0;
    /* The menu opened while saving does not matter: nothing is pressed. */
    fresh(); assert(!plat_video_start()); drain = 12000;
    assert(plat_video_stop() < 0); menu = 1;
    assert(plat_video_stop() < 0 && presses == 2); msleep(12000);
    assert(!plat_video_stop() && presses == 2); menu = 0;

    /* The switch is on but Canon's recorder ran: use the file counter. */
    fresh(); proxy = 1;
    assert(!plat_video_backend_block(CANON) && plat_video_backend_block(RAW));
    video_mode_resolution = 3;
    assert(!plat_video_backend_block(CANON) && plat_video_backend_block(RAW));
    assert(!plat_video_start() && plat_video_recorder() == MOVIE_REC_CANON && !plat_video_stop());
    snprintf(want, sizeof(want), "/DCIM/100EOS5D/IMG_%04d.MOV", card.file_number);
    clip_is(want);
    /* No recording at all: no clip, even with an older one present. */
    proxy = 0; video_mode_resolution = 0; fresh(); ignore = 1;
    assert(plat_video_start() == 1); now += 8000;
    assert(plat_video_start_poll() < 0);
    clip_is("");
    /* Split RAW requires the matching optional module, 4K25 and no other owner. */
    fresh(); split_on = 1; raw_on = 0;
    assert(plat_video_backend_block(RAW) && plat_video_backend_block(CANON));
    video_mode_resolution = 3;
    assert(plat_video_backend_block(RAW) && plat_video_start() < 0 && presses == 0);
    split_receipt = receipt;
    video_mode_fps = 24; assert(plat_video_backend_block(RAW)); video_mode_fps = 25;
    raw_on = 1;
    assert(plat_video_backend_block(CANON) && plat_video_backend_block(RAW));
    assert(plat_video_start() < 0 && presses == 0);
    raw_on = 0;
    assert(plat_video_backend_block(CANON) && !plat_video_backend_block(RAW));
    assert(!plat_video_start() && presses == 1);
    drain = 8000;
    assert(plat_video_stop() < 0 && plat_video_saving() && presses == 2);
    assert(plat_video_stop() < 0 && presses == 2);
    clip_is("");
    msleep(8000);
    strcpy(finished, "A:/RAW4K/S012300.MLV");
    strcpy(files[nfiles++], finished);
    assert(!plat_video_stop() && presses == 2);
    clip_is("/RAW4K/S012300.MLV");
    /* A later take cannot be attributed to a prior start. */
    fresh(); drain = 0;
    assert(!plat_video_start()); generation++;
    strcpy(finished, "A:/RAW4K/S012300.MLV");
    assert(!plat_video_stop()); clip_is("");
    return 0;
}
""")


def dma_ownership():
    folder = modules / 'raw_video/mlv_lite'
    main = (folder/'mlv_lite_5d4.c').read_text()
    lj = (folder/'fhd_lj.h').read_text()
    core = Path(__file__).with_name('function_overrides.c').read_text()

    def function(text, signature):
        start = text.index(signature)
        return text[start:text.index('\n}', start)+2] + '\n'

    run(common + f'#include "{folder / "fhd_ring.h"}"\n' + """
static struct fhd_ring fhd_ring;
static volatile int fhd_copy_slot = -1;
static int locked, srm_held=1, released, fhd_capture_run=1;
static unsigned cleaned;
#define MIN(a,b) ((a)<(b)?(a):(b))
#define FHD_STRIDE 2823616u
#define SRM_GRANT_BYTES (2*FHD_STRIDE+64)
static uint32_t srm_slot[1][2]={{0x10004,SRM_GRANT_BYTES}};
static int srm_usable(int i) { return i==0; }
static void dcache_clean(uint32_t base, uint32_t bytes) {
    assert(base==0x10040+cleaned && bytes<=256u*1024 && !fhd_ring.count);
    assert(bytes && !(bytes&63));
    cleaned+=bytes;
}
static uint32_t cli(void) { assert(!locked); return locked=1; }
static void sei(uint32_t irq) {
    assert(irq && locked && (fhd_copy_slot==0 || !fhd_ring.usable[0]));
    locked=0;
}
static void srm_release_all(void) {
    assert(!locked && fhd_copy_slot==-1);
    released++;
}
""" + function(main, 'static int fhd_begin_copy(')
        + function(main, 'static int fhd_copy_pending(')
        + function(main, 'static void dma_clean_range(uint32_t addr, uint32_t size)\n{')
        + function(main, 'static int fhd_add_srm_slots(')
        + function(main, 'static void fhd_return_srm(')
        + function(lj, 'static int lj_job_released(') + """
int main(void)
{
    assert(fhd_add_srm_slots()==2 && cleaned==2*FHD_STRIDE);
    assert(fhd_ring.addr[0]==0x40010080 && fhd_ring.addr[1]==0x40010080+FHD_STRIDE);
    assert(fhd_begin_copy()==0);
    fhd_return_srm();
    assert(!released && !fhd_ring.usable[0]);
    fhd_copy_slot=-1;
    fhd_return_srm();
    assert(released==1 && fhd_begin_copy()==-1);
    assert(fhd_periods(0,1,0)==1 && !fhd_periods(1,1,3000));
    assert(fhd_periods(1,1,80000)==2 && fhd_periods(1,2,120000)==3);
    assert(fhd_periods(1,2,30000u-(UINT32_MAX-9999u))==1);
    assert(fhd_periods(1,2,60000)==1 && fhd_periods(1,1,101000)==2);
    assert(fhd_periods(1,2,145000)==3 && fhd_periods(1,1,160000)==4);
    assert(fhd_missed(1,2,1)==0 && fhd_missed(2,2,1)==1 && fhd_missed(1,3,0)==2);
    assert(fhd_copy_valid(100,40,200,100,15000) && fhd_copy_valid(100,40,50,100,15000));
    assert(!fhd_copy_valid(100,40,199,100,15000) && !fhd_copy_valid(100,40,200,100,40000));
    assert(!fhd_copy_valid(100,40,200,100,90000)); /* same end after a full rewrite */
    assert(!fhd_copy_valid(100,40,0,100,15000));
    assert(!fhd_copy_valid(100,40,250,100,15000));
    assert(lj_job_released(1,1,1,0) && lj_job_released(0,0,0,0));
    assert(!lj_job_released(1,0,0,0)); /* timeout */
    assert(!lj_job_released(1,0,1,0)); /* late wake during Stop */
    assert(!lj_job_released(1,1,2,0)); /* extra completion */
    assert(!lj_job_released(1,1,1,1)); /* relay still registered */
    assert(!lj_job_released(0,0,1,0)); /* callback before Start */
    puts("FHD delayed SRM release, cadence and JPEG handoffs passed");
}
""")
    run(common + """
#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
static uint32_t get_us_clock(void) { return 123; }
""" + core[core.index('enum { PEPPER_BYTES'):core.index('enum pepper_redirect_state')]
        + core[core.index('static const uint32_t pepper_source'):core.index('static const uint32_t redirect_sample')]
        + core[core.index('enum { REC_MAX_BUFFERS'):core.index('/* CaptureResource dispatches')] + """
int main(void)
{
    rec_buffer_count=3;
    rec_active=1;
    rec_buffers[0].address=0x41000000;
    rec_buffers[1].address=0x42000000;
    rec_buffers[2].address=0x61000000;
    assert((pepper_source[0]^pepper_source[1]) & 0x20000000);
    assert(rec_writer_request(1)==0x61000000);
    rec_buffers[2].state=REC_READER;
    assert(rec_writer_request(0)==0x41000000);
    rec_buffers[0].state=REC_READER;
    assert(rec_writer_request(0)==0x42000000 && rec_stats[4]==1);
    rec_reader_complete(0x1000000+PEPPER_BYTES-1);
    assert(rec_buffers[0].state==REC_READER);
    rec_reader_complete(0x1000000+PEPPER_BYTES);
    assert(rec_buffers[0].state==REC_FREE && rec_inflight[0]==1 && !rec_queue_tail);
    rec_buffers[1].state=REC_READER;
    rec_reader_complete(0x2000000+PEPPER_BYTES);
    rec_reader_complete(0x2000000+PEPPER_BYTES);
    assert(rec_queue_tail==1 && rec_queue[rec_queue_head]==1 && rec_inflight[0]==-1);
    assert(rec_writer_request(0)==0x41000000);
    rec_reader_complete(0x21000000+PEPPER_BYTES);
    assert(rec_queue_tail==2 && rec_queue[1]==2 && rec_inflight[1]==-1 && rec_inflight[0]==0);
    puts("4K late reader recycling and current owner preservation passed");
}
""")

    pool = core[core.index('enum { PEPPER_BYTES'):core.index('/* CaptureResource dispatches')]
    pool = re.sub(r'^static const uint32_t redirect_sample = .*$', '', pool, flags=re.M)
    wrappers = function(core, 'static int trace_bayer_update(')
    wrappers += function(core, 'static int trace_4k_reader_start(').replace(
        '(volatile uint32_t *)stage_address', 'mock_stage')
    fixture = (Path(__file__).parent/'tests/redirect.c').read_text()
    run(common + fixture.replace('/* recorder pool */', pool).replace('/* wrappers */', wrappers))


def capture_worker():
    folder = modules / 'raw_video/mlv_lite'
    src = (folder/'mlv_lite_5d4.c').read_text()
    def section(a,b):
        return src[src.index(a):src.index(b,src.index(a))]
    settings = section('#define FHD_EDMAC', 'extern void dcache_clean')
    ownership = section('static volatile int fhd_capture_run', 'static uint32_t fhd_runs,')
    ownership += section('static void fhd_return_srm(', '#include "fhd_settings.h"')
    ownership += section('static int srm_valid_ram(', 'static int srm_rom_ok(')
    worker = section('static void fhd_capture_task(', '/* Limit the range')
    worker = worker.replace('*(const volatile uint32_t *)(FHD_EDMAC + 8)', 'live_cursor')
    worker = worker.replace('(void *)', '(void *)(uintptr_t)').replace(
        '(const volatile uint16_t *)', '(const volatile uint16_t *)(uintptr_t)')
    service = section('        if (fhd_stalled(get_ms_clock()))', '        /* 1080p always streams')
    retire = section('        if (fhd_retiring)\n        {', '        /* Refresh Canon composition')
    program = (folder/'tests/fhd_worker.c').read_text()
    program = program.replace('/* service */', service).replace('/* retire */', retire)
    program = program.replace('/* ownership */', ownership).replace('/* capture worker */', worker)
    run(common + f'#include "{folder / "fhd_ring.h"}"\n' + settings + program)


def jpeg_completion():
    folder = modules / 'raw_video/mlv_lite'
    src = (folder/'fhd_lj.h').read_text()
    profile = (folder/'fhd_profile.h').read_text()
    reasons = profile[profile.index('enum rp_failure_reason'):profile.index('struct rp_trace {')]
    defs = '\n'.join(re.findall(r'^#define LJ_(?:STALL_US|EMPTY|OUTMAX) .*$',src,re.M))
    helpers = src[src.index('static int lj_job_released('):src.index('/* v34:')]
    begin = src.index('    uint32_t size = 0, t0 = get_us_clock()',src.index('static uint32_t lj_encode('))
    dispatch = src[begin:src.index('\n}',begin)]
    fixture = (folder/'tests/lj_completion.c').read_text()
    run(common + f'#include "{folder / "fhd_lj_verify.h"}"\n' + reasons + defs + '\n'
        + fixture.replace('/* completion helpers */',helpers).replace('/* encoder dispatch */',dispatch))


def allocator():
    src = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    defs = '\n'.join(re.findall(r'^#define LJ_(?:ALIGN|OUTMAX|QMAX) .*$', src, re.M))
    mlv = (modules / 'raw_video/mlv_rec/mlv.h').read_text()
    vidf = mlv[mlv.rindex('typedef struct', 0, mlv.index('}  mlv_vidf_hdr_t;')):]
    vidf = vidf[:vidf.index('mlv_vidf_hdr_t;') + len('mlv_vidf_hdr_t;')]
    functions = src[src.index('static int lj_range_free'):src.index('static void lj_encoder_task')]
    store = '#include "' + str(modules / 'raw_video/mlv_lite/fhd_lj_store.h') + '"\n'
    run(common + defs + '\n' + store + vidf + """
static uint32_t lj_qhead, lj_qtail, lj_alloc_area, lj_alloc_pos, lj_tail_moves, lj_tail_max;
static struct { unsigned skips; } counters, *rp=&counters;
#define rp_on 1
static struct lj_record lj_q[LJ_QMAX];
static int lj_nareas = 1, lj_verify;
static uint32_t lj_area_start[2], lj_area_end[2];
""" + functions + """
int main(void)
{
    unsigned oversized = 0;
    uint32_t out = 0;
    const uint32_t base = 0x40000000;
    lj_area_start[0] = base;
    for (unsigned offset = 0; offset < LJ_ALIGN; offset += 4)
    {
        uint32_t pos = lj_alloc_pos = base + offset;
        uint32_t expected = ((pos + sizeof(mlv_vidf_hdr_t) + 4095) / 4096) * 4096;
        uint32_t end = expected + LJ_OUTMAX;
        lj_area_end[0] = end + 32;   /* oldest record is inside this grant */
        lj_qtail = UINT32_MAX;
        lj_qhead = 0;
        unsigned i = lj_qtail % LJ_QMAX;
        lj_q[i].hdr = end;
        lj_q[i].end = end + 32;
        assert(lj_alloc(&out) == pos && out == expected);
        lj_q[i].hdr = end - 4;
        assert(!lj_alloc(&out));
        if (expected - pos > LJ_ALIGN)
        {
            oversized++;
            lj_q[i].hdr = pos + LJ_ALIGN + LJ_OUTMAX;
            assert(!lj_alloc(&out));
        }
        lj_qtail = 0;
        lj_area_end[0] = end - 4;
        lj_nareas = 2;
        lj_area_start[1] = base + 0x1000000;
        lj_area_end[1] = lj_area_start[1] + LJ_ALIGN + LJ_OUTMAX;
        assert(lj_alloc(&out) == lj_area_start[1] && out == lj_area_start[1] + LJ_ALIGN);
        lj_alloc_area = 0;
        lj_nareas = 1;
    }
    assert(lj_tail_moves==1024 && lj_tail_max>=LJ_OUTMAX);
    assert(oversized == 7);
    lj_alloc_pos = base;
    lj_area_end[0] = base + 2*LJ_OUTMAX;
    lj_q[0].hdr = base + LJ_ALIGN + LJ_OUTMAX;
    lj_q[0].end = lj_q[0].hdr + 32;
    lj_qhead = LJ_QMAX;
    assert(!lj_alloc(&out));
    lj_verify = 1;
    lj_qhead = 1;
    assert(lj_alloc(&out) == base);
    /* Inject an out-of-order record. Verify must catch this even though
     * the oldest record alone leaves space for a complete reservation. */
    lj_qhead = 2;
    lj_q[1].hdr = base + LJ_ALIGN;
    lj_q[1].end = lj_q[1].hdr + 32;
    assert(!lj_alloc(&out) && lj_alloc_pos == base);
    lj_qhead = 0;
    lj_alloc_pos = 0xfffffff0;
    lj_area_end[0] = UINT32_MAX;
    lj_area_start[0] = lj_alloc_pos;
    assert(!lj_alloc(&out));
    puts("LJ92: 1024 offsets, segment rollover, live queue boundaries and address overflow passed");
}
""")


def prime_paths():
    folder = modules/'raw_video/mlv_lite'
    src = (folder/'fhd_lj.h').read_text()
    main = (folder/'mlv_lite_5d4.c').read_text()
    idle = main[main.index('static void lj_standby_poll(void)'):main.index('/* A second card is a destination')]
    start = src.index('static int lj_prime_target(')
    prime = src[start:src.index('\n}',src.index('static int lj_prime_ring(',start))+2]
    program = (folder/'tests/lj_standby.c').read_text().replace('#include "lj_standby.h"', (folder/'lj_standby.h').read_text())
    run(program.replace('/* recorder functions */',idle + prime))


def first_frame():
    folder = modules/'raw_video/mlv_lite'
    src = (folder/'fhd_lj.h').read_text()
    start = src.index('static void lj_capture_task(void *unused)\n{')
    worker = src[start:src.index('\n}',start)+2]
    worker = worker.replace('(const volatile uint16_t *)(', '(const volatile uint16_t *)(uintptr_t)(')
    start = src.index('    lj_offer_ring =')
    decision = src[start:src.index(';',start)+1]
    program = (folder/'tests/lj_first_frame.c').read_text()
    program = program.replace('#include "lj_standby.h"', (folder/'lj_standby.h').read_text())
    run(program.replace('/* capture worker */',worker).replace('/* offer decision */',decision))


def standby_phase():
    folder = modules/'raw_video/mlv_lite'
    src = (folder/'fhd_lj.h').read_text()
    start = src.index('static void lj_kick_guard(void)')
    end = src.index('\n}',src.index('static int lj_kick_to(',start))+2
    transfer = src[start:end].replace('static int lj_kick_to(', 'static int transfer(')
    start = src.index('static int lj_prime_target(')
    prime = src[start:src.index('\n}',src.index('static int lj_prime_ring(',start))+2]
    program = (folder/'tests/lj_phase.c').read_text()
    for name in ('fhd_lj_geometry.h','lj_standby.h'):
        program = program.replace(f'#include "{name}"', f'#include "{folder / name}"')
    run(program.replace('/* ACTUAL */',transfer).replace('/* PRIME */',prime))


def launch_phase():
    src = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    import check_lj_drain
    run(check_lj_drain.fixture(src))
    phase = src[src.index('static int lj_wait_ready_phase'):src.index('static uint32_t lj_encode(')]
    phase = phase.replace('uint32_t shb =', 'uintptr_t shb =')
    defs = '\n'.join(re.findall(r'^#define LJ_(?:KG_BEFORE|EMPTY) .*$', src, re.M))
    run(common + defs + """
static int lj_cap_alive=1, lj_drain_window;
static uint32_t lj_drain_floor;
static uint32_t gate, clock_us, polls, reads, lj_e_last, lj_kick_t, lj_kwait, lj_late_start, lj_deferred, next_swap;
static uint32_t lj_last_rise, lj_start_ph, lj_sleeps, lj_phase_miss;
#define lj_shadow_base() ((uintptr_t)&gate - 0x82408)
static void lj_e_poll(void) {
    polls++;
    if(next_swap && clock_us==next_swap){lj_e_last=next_swap;next_swap=0;}
}
#define msleep(ms) (clock_us+=(ms)*1000)
static uint32_t get_us_clock(void) { reads++; return clock_us+=1000; }
""" + phase + """
int main(void)
{
    uint32_t ready=0x20, elapsed;
    clock_us=lj_e_last=100000;
    assert(lj_wait_ready_phase(&ready,clock_us,&elapsed));
    assert(elapsed==2000 && lj_start_ph==2000 && lj_late_start==1);
    assert(lj_launch_current(clock_us));
    lj_cap_alive=0;
    assert(!lj_launch_current(clock_us));
    lj_cap_alive=1;
    assert(lj_last_rise==clock_us && !lj_sleeps);
    lj_e_last=clock_us; lj_kick_t=clock_us-2000;
    assert(lj_wait_ready_phase(&ready,clock_us,&elapsed));
    assert(lj_start_ph==LJ_KG_BEFORE-2000 && lj_kwait>0 && !lj_deferred);
    for(unsigned i=0;i<3;i++) {
        clock_us=lj_e_last=UINT32_MAX-24000;
        lj_kick_t=clock_us+(i==0 ? 113 : i==1 ? 112 : -100);
        next_swap=clock_us+40000;
        assert(lj_wait_ready_phase(&ready,clock_us,&elapsed));
        assert(!next_swap && lj_start_ph==2000 && lj_deferred==i+1);
    }
    gate=1u<<28;
    lj_e_last=0;
    assert(lj_wait_ready_phase(&ready,clock_us,&elapsed) && lj_start_ph==UINT32_MAX);
    gate=0;
    clock_us=UINT32_MAX-150000;
    assert(lj_wait_ready_phase(&ready,clock_us,&elapsed) && lj_phase_miss==1);
    ready=0;
    assert(!lj_wait_ready_phase(&ready,clock_us,&elapsed) && !elapsed && lj_phase_miss==2);
    assert(reads==polls+8);
    puts("LJ92 launch phase, kick guard, fallback, wrap, timeout and clock reads passed");
}
""")


def raw_ownership():
    src=(modules/'raw_video/mlv_lite/mlv_lite_5d4.c').read_text()
    lj=(modules/'raw_video/mlv_lite/fhd_lj.h').read_text()
    start=lj.index('if (lj_meter.mode && lj_cap_run && captured-f')
    offer=lj[start:lj.index('{',start)]
    run(common + """
#define RAW_ARMED 3
#define LJ_RUN_MAX 6
static int can_sample(unsigned ml_rec_request, unsigned captured, unsigned f,
                      unsigned lj_qhead, unsigned lj_qtail, int lj_cap_run)
{
    struct {int mode;} lj_meter={1};
    """ + offer + """
        return 1;
    return 0;
}
int main(void)
{
    assert(can_sample(1,12,10,7,1,1));
    assert(!can_sample(1,13,10,7,1,1));
    assert(!can_sample(1,11,10,8,1,1));
    assert(!can_sample(1,11,10,4,UINT32_MAX-2,1));
    assert(can_sample(RAW_ARMED,13,10,32,0,1));
    assert(!can_sample(RAW_ARMED,13,10,32,0,0));
    puts("Backlogged RAW writer and encoder defer metering, PRE history retained");
}
""")
    lj = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    start = lj.index('            uint32_t irq = cli();', lj.index('/* Never revive'))
    trigger = lj[start:lj.index('            lj_auto_mode=0;', start)]
    proxy=src[src.index('static int fhd_canon_proxy'):src.index('static void raw4k_task(void)\n{')]
    ui=(modules / 'raw_video/mlv_lite/clip_info_ui.h').read_text()
    marker=ui[ui.index('static int clip_mark_key'):ui.index('static MENU_SELECT_FUNC(slate_number)')]
    key=src[src.index('#define RAW_5D4_REC_BUTTON'):src.index('void mlv_lite_5d4_update(')]
    race=src[src.index('        if (ml_rec_request && (!raw4k_enabled'):src.index('        if ((ml_rec_request==RAW_TEST_CAPTURE')]
    assert 'RECORDING_H264_STARTED && movie_is_fhd25() && fhd_canon_proxy()' in src
    run(common + """
#define RAW_ARMED 3
#define movie_is_fhd25() fhd
#define gui_menu_shown() menu
#define NotifyBox(...) ((void)0)
#define rp_request(remote) assert(!(remote) && locked && !ml_rec_request)
static int fhd=1, menu, raw4k_enabled=1, lv=1, RECORDING_H264;
#define RAW_USB_ONLY 6
static int usb_pending;
static int raw_canon_video, raw_lossless, ml_rec_request, session_active, ml_only;
static int lj_engine_dead, fhd_retiring, history_choice, timer_choice, loss_choice;
static int inject_at, injected, locked;
static uint32_t cli(void)
{
    assert(!locked);
    if (inject_at && --inject_at==0) ml_rec_request=injected;
    locked=1;
    return 42;
}
static void sei(uint32_t state) { assert(locked && state==42); locked=0; }
static int commit_history(void)
{
    do {
""" + trigger + """
        return 1;
    } while (0);
    return 0;
}
#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
#define RECORDING_H264_STARTED RECORDING_H264
#define get_us_clock() 42
static int raw_5d4_marker, marks;
static void clip_mark(uint64_t us) { assert(us==42); marks++; }
""" + marker + proxy + key + """
#define rec() mlv_lite_5d4_keypress(RAW_5D4_REC_BUTTON)
int main(void)
{
    session_active=ml_only=ml_rec_request=1;
    assert(mlv_lite_5d4_keypress(0x21) && !marks);
    raw_5d4_marker=1;
    assert(!mlv_lite_5d4_keypress(0x21) && marks==1 && ml_rec_request==1);
    ml_rec_request=RAW_ARMED;
    assert(mlv_lite_5d4_keypress(0x21) && marks==1);
    session_active=ml_only=ml_rec_request=raw_5d4_marker=0;
    raw_canon_video=1;
    lj_engine_dead=1;
    assert(rec() && !ml_rec_request);
    raw_canon_video=0;
    assert(!rec() && !ml_rec_request);
    lj_engine_dead=0; fhd_retiring=1;
    assert(!rec() && !ml_rec_request);
    raw_canon_video=1;
    assert(rec() && !ml_rec_request);
    fhd_retiring=0;
    /* No card lookup or file I/O in the key hook. */
    for (raw_canon_video=0;raw_canon_video<=1;raw_canon_video++)
        for (raw_lossless=0;raw_lossless<=6;raw_lossless++) {
            int proxy=raw_canon_video && !raw_lossless;
            assert(rec()==proxy && ml_rec_request==!proxy);
            if(!proxy) assert(!rec() && !ml_rec_request);
        }
    raw_lossless=1; raw_canon_video=0;
    inject_at=2; injected=2; /* remote claims during GUI validation */
    assert(!rec() && ml_rec_request==2 && !locked);
    assert(!rec() && !ml_rec_request && !locked);
    history_choice=1;
    assert(!rec() && ml_rec_request==RAW_ARMED);
    inject_at=1; injected=0;
    assert(!commit_history() && !ml_rec_request && !locked);
    assert(!rec() && commit_history() && ml_rec_request==1 && !locked);
    assert(!rec() && !ml_rec_request);
    assert(!rec() && ml_rec_request==RAW_ARMED);
    assert(!rec() && ml_rec_request==1);
    RECORDING_H264=1;
""" + race + """
    assert(!ml_rec_request && rec()); /* let Canon stop its own recording */
    RECORDING_H264=0;
    session_active=ml_only=1;
    assert(!rec() && !ml_rec_request);
    session_active=ml_only=0;
    fhd=0;
    assert(rec() && !ml_rec_request);
    puts("FHD RAW ownership, explicit proxy, PRE, blocked writer and 4K routing passed");
}
""")


def startup():
    src = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    prepare = src[src.index('static int lj_start_requested(void)\n{'):src.index('static void record_lj_session')]
    run(common + """
#define usb_running 0
#define usb_emit(...) 0
#include <string.h>
#define MAX(a,b) ((a)>(b)?(a):(b))
#define SIZE (16u<<20)
#define dma_clean_range(a,n) assert((a)==(uintptr_t)area && (n)==SIZE)
#define RESERVE_BYTES (64u<<20)
#define bmp_printf(...) ((void)0)
#define REC_LINE(...) ((void)0)
#define lj_hb_mark() ((void)0)
#define lj_wlog(...) ((void)0)
#define movie_is_fhd25() 1
#define srm_pending() pending
struct output { void *file; uint64_t written; };
struct card_info { const char *type; };
typedef struct { char blockType[4]; uint32_t blockSize; } mlv_hdr_t;
static uint32_t area[SIZE/4];
static uintptr_t lj_area_start[]={(uintptr_t)area}, lj_area_end[]={(uintptr_t)(area+SIZE/4)};
static unsigned raw4k_enabled=1, ml_rec_request=1, lv=1, RECORDING_H264, srm_held=1, pending;
static unsigned lj_prewrite, lj_warmup_blocks, lj_warmup_max_ms, lj_warmup_us;
static unsigned delay, writes, cancel, fail;
static int lj_hb_enabled=1;
static struct {unsigned start,active;} lj_pad_wait;
static uint64_t now;
#define get_us_clock() now
static int FIO_WriteFile(void *file, mlv_hdr_t *hdr, unsigned size)
{
    assert(size==SIZE && hdr->blockSize==SIZE && !memcmp(hdr->blockType,"NULL",4));
    assert(!area[SIZE/4-1] && lj_pad_wait.active==writes+1);
    writes++;
    now += delay;
    if (cancel) ml_rec_request=0;
    return size-fail;
}
""" + prepare + """
int main(void)
{
    struct output out={0};
    area[SIZE/4-1]=42;
    assert(lj_prepare_card(&out,0,UINT64_MAX) && !writes && area[SIZE/4-1]==42);
    lj_prewrite=1;
    pending=1;
    assert(!lj_start_requested() && lj_prepare_card(&out,0,UINT64_MAX) && !writes);
    pending=0;
    assert(lj_prepare_card(&out,0,RESERVE_BYTES+2*SIZE) && !writes);
    fail=1;
    assert(!lj_prepare_card(&out,0,UINT64_MAX) && writes==1 && !out.written && !lj_pad_wait.active);
    writes=fail=0;
    cancel=1;
    assert(lj_prepare_card(&out,0,UINT64_MAX) && writes==1 && !lj_start_requested());
    ml_rec_request=1;
    cancel=writes=0;
    delay=6000000;
    assert(lj_prepare_card(&out,0,UINT64_MAX) && writes==1 && lj_warmup_us==delay);
    writes=0;
    delay=310000;
    assert(lj_prepare_card(&out,0,UINT64_MAX) && writes==1);
    assert(lj_warmup_blocks==1 && lj_warmup_max_ms==6000);
    writes=0;
    RECORDING_H264=1;
    assert(!lj_start_requested() && lj_prepare_card(&out,0,UINT64_MAX) && !writes);
    RECORDING_H264=0;
    delay=200000;
    assert(lj_prepare_card(&out,0,UINT64_MAX) && writes==4 && out.written==7*SIZE);
    puts("LJ92 direct start, cancellation, reserve, short write and warm-up bounds passed");
}
""")


def exposure_samples():
    src = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    code = src[src.index('struct lj_exposure {'):src.index('static struct lj_samples lj_source')]
    run(common + """
#define COUNT(x) (sizeof(x)/sizeof((x)[0]))
static struct {int raw_iso, raw_iso_auto, raw_shutter, raw_aperture;} lens_info;
""" + code + """
int main(void) {
    lj_exposure_note(-1,UINT32_MAX);
    lj_exposure_note(0,0);
    lj_exposure_note(1,40000);
    assert(lj_exp_count==2);
    for (int i=2; i<102; i++) {
        lens_info.raw_iso_auto=i;
        lj_exposure_note(i,40000*i);
    }
    lj_exposure_note(-2,5000000);
    assert(lj_exp_count==64 && lj_exp_dropped==39);
    assert(lj_exp[0].tick==UINT32_MAX && lj_exp[1].frame==0 && lj_exp[2].auto_iso==2);
    assert(lj_exp[63].frame==-2 && lj_exp[63].auto_iso==101);
    puts("Exposure change trace, counter wrap, bounded history and endpoints passed");
}
""")


def audio_alignment():
    src = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    start = src.index('static int lj_aud_write(')
    first = src[start:src.index('    unsigned budget = LJ_AUD_BPS/2;', start)]
    defs = '\n'.join(re.findall(r'^#define LJ_AUD_(?:RATE|CH|BPS) .*$', src, re.M))
    run(common + defs + """
#include <string.h>
typedef int mlv_audf_hdr_t;
struct output { int ok; };
static unsigned lj_aud_base=1, out_audio_ch=1, out_audio_ch_dead, lj_aud_started_write;
static unsigned lj_aud_t0_valid=1, lj_aud_cbs=4, lj_aud_t0=1000000, lj_aud_rpos;
static unsigned lj_aud_err, lj_aud_skip_left, stops, writes, fail;
static int lj_aud_offset_us, lj_aud_zero[4];
static void lj_aud_stop(void) { stops++; }
static int lj_aud_emit(struct output *out, int *h, unsigned n, uint64_t *total)
{
    assert(h==lj_aud_zero && n==LJ_AUD_BPS/2);
    writes++;
    if (fail) return out->ok=0;
    *total+=n;
    return 1;
}
""" + first + """
    return 1;
}
int main(void)
{
    struct output out={1};
    uint64_t total=0;
    lj_aud_rpos=4;
    assert(lj_aud_write(&out,500000,LJ_AUD_BPS,0,&total));
    assert(lj_aud_offset_us==-500000);
    assert(out.ok && out_audio_ch_dead && lj_aud_err==0x80 && stops==1 && !writes);
    assert(lj_aud_write(&out,500000,LJ_AUD_BPS,1,&total) && stops==1 && !writes);
    out_audio_ch_dead=lj_aud_err=0;
    lj_aud_rpos=LJ_AUD_BPS+4;
    assert(lj_aud_write(&out,2000000,LJ_AUD_BPS,1,&total) && out.ok && stops==2 && !writes);
    out_audio_ch_dead=lj_aud_err=0;
    lj_aud_rpos=LJ_AUD_BPS;
    assert(lj_aud_write(&out,2000000,LJ_AUD_BPS,1,&total) && lj_aud_started_write && !lj_aud_skip_left);
    lj_aud_rpos=lj_aud_started_write=0;
    assert(lj_aud_write(&out,500000,LJ_AUD_BPS,1,&total) && total==LJ_AUD_BPS/2 && writes==1);
    lj_aud_started_write=0; fail=1;
    assert(!lj_aud_write(&out,500000,LJ_AUD_BPS,1,&total) && !out.ok && writes==2);
    puts("PRE alignment loss isolates PCM, exact trim, silence and card failure passed");
}
""")


def audio_endpoint():
    folder = modules / 'raw_video/mlv_lite'
    src = (folder / 'fhd_lj.h').read_text()
    code = src[src.index('static int lj_aud_write('):src.index('static void lj_save_log(')]
    defs = '\n'.join(re.findall(r'^#define LJ_(?:QMAX|RUN_MAX|AUD_(?:RATE|CH|BPS|CAP|BUF|RESERVE|BATCH)) .*$', src, re.M))
    run(common + defs + '\n' + f'#include "{folder / "pcm_monitor.h"}"\n#include "{folder / "clip_time.h"}"\n' + r"""
#include <string.h>
#define MIN(a,b) ((a)<(b)?(a):(b))
#define get_ms_clock() 0
typedef struct { uint32_t word[6]; } mlv_audf_hdr_t;
struct output { int ok; };
static struct pcm_monitor sound_meter,sound_right;
static struct { unsigned period,frames,last; } clip;
static struct { unsigned tick; } lj_q[LJ_QMAX];
static unsigned lj_qhead,lj_qtail,lj_aud_wpos,lj_aud_rpos,lj_aud_drop,lj_aud_gap;
static unsigned lj_aud_base=1,out_audio_ch=1,out_audio_ch_dead,lj_aud_started_write;
static unsigned lj_aud_t0_valid=1,lj_aud_t0,lj_aud_skip_left,lj_aud_take,lj_aud_cbs;
static unsigned lj_aud_err,lj_aud_bytes_out,waits,deliver;
static int lj_aud_offset_us;
static uint8_t ring[0x180000],lj_aud_zero[64+96000];
static uint8_t *lj_aud_ptr(unsigned pos){return ring+64+pos%LJ_AUD_CAP;}
static void lj_aud_stop(void){lj_aud_take=0;}
static void msleep(unsigned ms){
    assert(ms==10 && lj_aud_take);
    if (++waits==deliver) lj_aud_wpos+=LJ_AUD_BPS/2;
}
static int lj_aud_emit(struct output *o,mlv_audf_hdr_t *h,unsigned n,uint64_t *sum){
    assert(o->ok && n && !(n%4));
    if ((void*)h!=(void*)lj_aud_zero){
        assert((uint8_t*)(h+1)==lj_aud_ptr(lj_aud_rpos));
        assert(n<=lj_aud_wpos-lj_aud_rpos && n<=LJ_AUD_CAP-lj_aud_rpos%LJ_AUD_CAP);
    }
    lj_aud_bytes_out+=n;
    *sum+=n;
    return 1;
}
""" + code + r"""
static void trial(unsigned frames,unsigned before,unsigned after,unsigned delay,unsigned start){
    struct output out={1};
    uint64_t sum=0;
    unsigned bytes=frames*3840*LJ_AUD_CH;
    before*=LJ_AUD_CH; after*=LJ_AUD_CH;
    lj_aud_started_write=lj_aud_bytes_out=lj_aud_err=lj_aud_skip_left=waits=0;
    lj_aud_take=1; lj_aud_cbs=10; deliver=delay==60?0:delay;
    lj_aud_t0=start-1000000u;
    lj_aud_rpos=before;
    lj_aud_wpos=LJ_AUD_BPS+after;
    clip.period=40000;
    clip.frames=1;
    clip.last=start;
    lj_qtail=UINT32_MAX;
    lj_qhead=0;
    lj_q[LJ_QMAX-1].tick=start+(frames-1)*40000;
    assert(lj_aud_limit(start)==bytes);
    assert(lj_aud_write(&out,start,bytes,0,&sum) && sum<=bytes && !waits);
    assert(lj_aud_offset_us==1000000);
    clip.last=lj_q[LJ_QMAX-1].tick;
    lj_qtail=lj_qhead;
    assert(lj_aud_limit(start)==bytes);
    lj_aud_finish(start,bytes);
    assert(!lj_aud_take && waits==delay);
    assert(lj_aud_write(&out,start,bytes,1,&sum));
    assert(!lj_aud_err && sum==(delay==60?after:bytes));
    assert(lj_aud_rpos==LJ_AUD_BPS+sum);
}
static void continuous(void){
    struct output out={1};
    uint64_t sum=0;
    unsigned start=UINT32_MAX-900000;
    lj_aud_t0=start-500000;
    lj_aud_take=1;
    lj_aud_started_write=lj_aud_bytes_out=lj_aud_skip_left=lj_aud_err=0;
    lj_aud_wpos=lj_aud_rpos=waits=deliver=0;
    lj_qhead=lj_qtail=0;
    clip.period=40000;
    /* Alternate callback phases and block the writer for three seconds
     * across multiple ring wraps. PCM never advances past published video. */
    for(unsigned i=1;i<=3000;i++){
        clip.frames=i;
        clip.last=start+(i-1)*clip.period;
        lj_aud_cbs=1+i*40/500;
        lj_aud_wpos=lj_aud_cbs*LJ_AUD_BPS/2;
        assert(lj_aud_wpos-lj_aud_rpos<=LJ_AUD_CAP-64);
        if(i%250<75)continue;
        assert(lj_aud_write(&out,start,lj_aud_limit(start),0,&sum));
        assert(sum<=i*3840*LJ_AUD_CH && !lj_aud_err);
    }
    lj_aud_wpos+=3*LJ_AUD_BPS/2;
    lj_aud_finish(start,lj_aud_limit(start));
    assert(lj_aud_write(&out,start,lj_aud_limit(start),1,&sum));
    assert(sum==120*LJ_AUD_BPS && !waits && !lj_aud_take);
}
int main(void){
    for(out_audio_ch=1;out_audio_ch<=2;out_audio_ch++){
    lj_aud_drop=lj_aud_gap=0;
    continuous();
    trial(75,64000,480000,0,UINT32_MAX-100000);
    trial(110,0,672000,0,0);
    trial(125,0,444000,50,1000000);
    trial(125,0,444000,60,1000000);
    trial(1,0,0,1,1000000);
    trial(190,96000,740000,0,5000000);
    clip.last=1000001;
    assert(lj_aud_limit(0)==99840*LJ_AUD_CH);
    /* Past 71.6 minutes the tick has wrapped, the clip has not. */
    for(unsigned i=1;i<=6000;i++) { clip.last=1000001+i*1000000u; lj_aud_limit(0); }
    assert(clip.last==(uint32_t)(1000001+6000000000ull) && lj_aud_limit(0)==(6001000001ull+40000)*LJ_AUD_BPS/1000000/4*4);
    lj_aud_take=1; lj_aud_gap=1; waits=0;
    lj_aud_finish(0,99840);
    assert(!waits && !lj_aud_take);
    }
    puts("Mono/stereo PCM endpoint: blocked writer, PRE, late/missing callback, gap, ring and clock wrap passed");
}
""")


def menu_handoff():
    mf = modules / 'mfconf'
    src = (mf / 'mfconf.c').read_text()
    take = src[src.index('static int take_menu_request'):src.index('#include "marks_ui.h"')]
    ui = (mf / 'marks_ui.h').read_text()
    sample = ui[ui.index('static struct focus_marks'):ui.index('static const char *marks_label')]
    store = ui[ui.index('static void store_mark'):ui.index('static MENU_SELECT_FUNC(mark_a)')]
    run(common + f'#include "{mf / "focus_marks.h"}"\n' + """
static int locked, inject;
static volatile int slot=1;
static unsigned cli(void) { assert(!locked); locked=1; return 42; }
static void sei(unsigned state) {
    assert(locked && state==42);
    locked=0;
    if (inject) { slot=-1; inject=0; }
}
#define LV_NON_PAUSED 1
#define RECORDING 0
#define get_halfshutter_pressed() 0
static struct { unsigned lens_exists, lens_serial, lens_id, focal_len, focus_dist; }
    lens_info={1,45,7,50,100};
""" + take + sample + store + """
int main(void)
{
    inject=1;
    assert(take_menu_request(&slot)==1 && take_menu_request(&slot)==-1);
    assert(!take_menu_request(&slot) && !locked);
    struct focus_marks a,b;
    store_mark(0); lens_info.focus_dist=200; store_mark(1);
    assert(marks_current(&a)==200 && marks_on && !marks_drawn);
    lens_info.lens_serial++;
    assert(marks_current(&b)==200 && !b.cm[0] && !b.cm[1]);
    assert(a.serial==45 && a.cm[0]==100 && a.cm[1]==200 && !locked);
    puts("Menu command handoff and lens-bound focus snapshots passed");
}
""")


def audio_split():
    folder = modules / 'raw_video/mlv_lite'
    core = (folder / 'mlv_lite_5d4.c').read_text()
    src = (folder / 'fhd_lj.h').read_text()
    defs = '\n'.join(re.findall(r'^#define (?:FILE_LIMIT|LJ_AUD_RATE|LJ_AUD_CH|LJ_AUD_BPS) .*$', core+'\n'+src, re.M))
    lifecycle = core[core.index('struct output {'):core.index('/* fileCount is byte 26')]
    lifecycle = lifecycle[:lifecycle.index('static void write_marks(')] + lifecycle[lifecycle.index('static void close_chunk('):]
    emit = src[src.index('static int lj_aud_emit('):src.index('/* Write queued audio.')]
    cover = core[core.index("static void cover_torn_block("):core.index("/* The frame's VIDF header")]
    count = re.search(r'int count = out\.chunk [^;]+;', src)[0]
    run(common + f'#include "{folder / "fhd_lj_decisions.h"}"\n' + defs + r"""
#define usb_running 0
#define usb_emit(...) 0
#include <string.h>
typedef struct {
    char type[4];
    uint32_t blockSize;
    uint64_t timestamp;
    uint32_t frameNumber, frameSpace;
} mlv_audf_hdr_t;
typedef struct { char type[4]; uint32_t blockSize; uint64_t timestamp; } mlv_hdr_t;
static int repair_count, repair_result=16, fail_seek;
static uint32_t repaired;
static unsigned out_audio_ch=1, lj_aud_bytes_out, lj_aud_frames, lj_aud_err, mlv_stop_flags;
static uint64_t write_bytes, audio_block_bytes;
static int exists[2], short_write, fail_header, headers[2], notices;
static unsigned char retained[2][1024];
static FILE *FIO_CreateFile(const char *name) {
    int i = !strcmp(name,"clip.M00");
    assert(i || !strcmp(name,"clip.MLV"));
    exists[i]=1;
    return i ? stderr : stdout;
}
static int fail_remove;
static int FIO_RemoveFile(const char *name) {
    assert(!strcmp(name,"clip.M00"));
    if (fail_remove) return -1;
    exists[1]=0;
    return 0;
}
static int write_headers(FILE *file, unsigned v, unsigned a, int chunk) {
    assert((file==stderr)==chunk);
    headers[chunk]=a;
    return !fail_header;
}
static int FIO_WriteFile(FILE *file, const void *buf, unsigned n) {
    if (!memcmp(buf,"NULL",4)) {
        assert(n==16);
        repair_count++;
        repaired=((const mlv_hdr_t *)buf)->blockSize;
        return repair_result;
    }
    const mlv_audf_hdr_t *h=buf;
    assert(!memcmp(h->type,"AUDF",4) && h->blockSize==n && n==sizeof(*h)+1024);
    memcpy(retained[file==stderr],h+1,1024);
    return n-short_write;
}
#define FIO_SeekSkipFile(f,n,whence) ((int64_t)(n) - ((n) && fail_seek))
#define FIO_CloseFile(f) ((void)0)
#define NotifyBox(ms,msg) notices++
#define header_bytes() 380
#define set_type(h,name) memcpy((h)->type,name,4)
#define get_us_clock() 0
#define lj_hb_mark() ((void)0)
#define rp_now() 0
#define rp_elapsed(m,t) ((void)(t))
#define lj_wlog(t,n,b,a) ((void)(t))
""" + lifecycle + cover + emit + r"""
static void scenario(int split, int more, int torn) {
    struct output out={.base="clip.MLV"};
    struct { mlv_audf_hdr_t h; unsigned char pcm[1024]; } block;
    uint64_t total=0;
    lj_aud_frames=lj_aud_bytes_out=lj_aud_err=mlv_stop_flags=0;
    write_bytes=audio_block_bytes=0;
    repair_count=0;
    short_write=torn;
    exists[1]=headers[1]=0;
    assert(open_chunk(&out));
    out.frames=1;
    out.written=FILE_LIMIT-sizeof(block)+4*split;
    for(unsigned i=0;i<1024;i++) block.pcm[i]=(unsigned char)(i*13);
    uint64_t before=split ? header_bytes() : out.written;
    assert(lj_aud_emit(&out,&block.h,1024,&total)==!torn);
    int bytes=(int)sizeof(block)-torn;
    int attempted=torn && bytes>0 && bytes<(int)sizeof(block) && !fail_seek;
    assert(repair_count==attempted);
    if (attempted) assert(repaired==(unsigned)(bytes<16 ? 16 : bytes));
    assert(out.written==before+(torn ? (attempted && repair_result==16 ? repaired : 0) : sizeof(block)));
    if (more) out.frames++;
""" + count + r"""
    close_chunk(&out);
    assert(count==1+(split && !torn));
    assert(exists[0] && exists[1]==(split && !torn));
    assert(headers[split]==!torn && !headers[!split]);
    assert(out.ok==!torn && lj_aud_frames==!torn && lj_aud_bytes_out==1024u*!torn);
    assert(write_bytes==audio_block_bytes && write_bytes==sizeof(block)*!torn);
    if (torn) assert(mlv_stop_flags==8 && lj_aud_err);
    else assert(!memcmp(retained[split],block.pcm,1024));
}
int main(void) {
    scenario(0,0,0); scenario(1,1,0); scenario(1,0,0);
    scenario(0,0,1); scenario(1,0,1);
    int n=sizeof(mlv_audf_hdr_t)+1024;
    scenario(0,0,n-3); scenario(0,0,n); scenario(0,0,n+1); scenario(0,0,-1);
    fail_seek=1; scenario(0,0,1); fail_seek=0;
    repair_result=5; scenario(0,0,1); repair_result=16;
    struct output out={.base="clip.MLV"};
    assert(open_chunk(&out));
    out.frames=1;
    fail_header=1;
    close_chunk(&out);
    assert(!out.ok && notices==1);
    fail_header=0;
    out.chunk=1;
    assert(open_chunk(&out));
    fail_remove=1;
    close_chunk(&out);
    assert(!out.ok && !out.file && exists[1] && notices==2);
    out.chunk=100;
    assert(!open_chunk(&out) && !out.frames && !out.audio_frames);
    puts("PCM split, exact fit, tail bytes, short writes, header failure and split cap passed");
}
""")


def video_short_write():
    src = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    start = src.index('    if (wrote != (int)bytes)', src.index('static int lj_write_run'))
    failure = src[start:src.index('    write_bytes += bytes;', start)]
    run(common + """
#define LJ_QMAX 4
static struct { unsigned hdr,end; } lj_q[LJ_QMAX];
struct output { unsigned written,frames,ok; FILE *file; };
static unsigned covered,mlv_stop_flags;
static void cover_torn_block(FILE *file,unsigned *position,unsigned torn){covered=torn;}
static int result(struct output *out, int wrote, int *written_frames){
    unsigned t=3,bytes=240;
    int k=2;
""" + failure + """
    return 1;
}
static void check(int wrote,unsigned whole,unsigned torn){
    struct output out={1000,5,1};
    int n=-1;
    covered=mlv_stop_flags=0;
    assert(!result(&out,wrote,&n) && !out.ok && mlv_stop_flags==8);
    assert(n==(int)whole && out.frames==5+whole && out.written==1000+whole*100);
    assert(covered==torn);
}
int main(void){
    lj_q[3].end=100;
    lj_q[0].hdr=100; lj_q[0].end=240;
    check(-1,0,0); check(0,0,0); check(1,0,1); check(100,1,0);
    check(115,1,15); check(239,1,139); check(241,0,0);
    puts("Torn video batch counts only confirmed whole frames across FIFO wrap");
}
""")


def uncompressed_short_write():
    src = (modules / 'raw_video/mlv_lite/mlv_lite_5d4.c').read_text()
    start = src.index('    int complete = n;', src.index('static int fhd_write_run('))
    result = src[start:src.index('\n}', start)]
    run(common + """
#define FHD_STRIDE 100
#define MAX(a,b) ((a)>(b)?(a):(b))
struct output { uint64_t written; unsigned frames,ok; FILE *file; };
static unsigned mlv_stop_flags,write_bytes,write_us_total,write_us_max,fhd_runs,fhd_run_frames;
static unsigned clip, covered;
static struct { unsigned tick[3]; } fhd_ring;
#define fhd_ring_peek(r,j) (j)
#define clip_frame(c,t) ((void)(t), ++*(c))
static void cover_torn_block(FILE *file,uint64_t *position,unsigned torn){covered=torn;}
static int account(struct output *out,int wrote){
    int n=3;
    unsigned bytes=n*FHD_STRIDE, elapsed=10;
""" + result + """
}
static void check(int wrote, int whole, unsigned torn){
    struct output out={1000,5,1,stdout};
    clip=covered=mlv_stop_flags=0;
    assert(account(&out,wrote)==whole && clip==(unsigned)whole);
    assert(out.frames==5u+whole && out.written==1000u+whole*FHD_STRIDE);
    assert(covered==torn && out.ok==(wrote==300) && mlv_stop_flags==(wrote==300?0:8));
}
int main(void){
    check(300,3,0); check(200,2,0); check(209,2,9);
    check(7,0,7); check(-1,0,0); check(301,0,0);
    assert(fhd_runs==1 && fhd_run_frames==3 && write_bytes==300 && write_us_total==10 && write_us_max==10);
    puts("Uncompressed FHD preserves complete frames after a short write");
}
""")


def split_final_status():
    src = (modules / 'raw_video/mlv_lite/mlv_lite_5d4.c').read_text()
    patch = src[src.index('static int patch_file_counts('):src.index('/* Crop, then write')]
    run(common + """
#include <string.h>
struct output { int chunk, frames, ok; };
#define write_marks(out) ((void)(out))
#define close_chunk(out) ((void)(out))
#define NotifyBox(ms,msg) ((void)0)
static unsigned mlv_stop_flags=8, visited, closed, short_at;
static unsigned char piece[2][64];
static void chunk_name(const struct output *out,int c,char *name,int len){ name[0]='0'+c; }
static FILE *open_piece(char *name){
    assert(name[0]=='0'+visited);
    return visited++ ? stderr : stdout;
}
#define FIO_OpenFile(name,mode) open_piece(name)
#define FIO_CloseFile(f) (closed++)
#define FIO_SeekSkipFile(f,offset,mode) (offset)
static int FIO_WriteFile(FILE *f,const void *data,unsigned n){
    assert(n==6);
    unsigned written=visited==short_at ? n-1 : n;
    memcpy(piece[f==stderr]+26,data,written);
    return written;
}
""" + patch + """
int main(void){
    struct output out={0};
    unsigned char expected[6]={2,0,8,0,0,0};
    memset(piece,0xa5,sizeof(piece));
    assert(patch_file_counts(&out,2) && visited==2 && closed==2);
    for(int i=0;i<2;i++){
        assert(!memcmp(piece[i]+26,expected,sizeof(expected)));
        assert(piece[i][25]==0xa5 && piece[i][32]==0xa5);
    }
    visited=closed=0; short_at=1;
    assert(!patch_file_counts(&out,2) && visited==2 && closed==2);
    visited=closed=short_at=mlv_stop_flags=0;
    out.chunk=1;
    int failures=0;
    finish_uncompressed(&out,&failures);
    assert(failures==1 && visited==1 && closed==1);
    assert(piece[0][26]==1 && piece[0][28]==8);
    puts("Split headers preserve final stop status, including a failed first rollover");
}
""")


def strip_send_ownership():
    folder = modules / 'raw_video/mlv_lite'
    third = (modules / 'jp_recorder/third.h').read_text()
    stream = third[third.index('static int jp_send_buffer'):third.index('static void cleanup')]
    queue = (folder / 'jp_queue.h').read_text()
    wait = queue[queue.index('static int jp_wait_slot'):queue.index('static void jp_publish')]
    recorder = (folder / 'jp_recorder.c').read_text()
    dispose = recorder[recorder.index('int jp_dispose(void)'):]
    for mode in ('', '#define JP_ROLL 1\n'):
        run(common + mode + """
#define JP_QUEUE 1
enum { PTP_RC_GeneralError, PTP_RC_OK, JP_RELEASE, JP_GUARD, JP_CHANGED, JP_BYTES=256 };
struct ptp_msg { unsigned id, session, transaction, param[5], param_count; };
struct ptp_context {
    unsigned handle;
    int (*send_data)(unsigned,void*,unsigned,unsigned,unsigned,unsigned,unsigned);
    int (*send_resp)(unsigned,struct ptp_msg*);
};
static unsigned jp_out[6][4], jp_sent, jp_ready_count=1, jp_input[6];
static unsigned jp_send_uncertain, pinned, jp_verified, attached, words[50][3], jp_wait[6];
static unsigned sends, frees, cleanups, fail;
static void *jp_grants[6];
#define parked() 1
#define get_us_clock() 0u
#define msleep(n) ((void)0)
#define cleanup() (cleanups++)
#define fio_free(p) (frees++)
#ifdef JP_ROLL
static unsigned jp_goal, jp_stop, jp_limit, jp_seq[6][3];
static struct { unsigned direct,io_error,tail,metadata[2][6],captured,fault; } jr;
#define jp_pump() ((void)0)
#define jp_safe(i) 1
#define jp_stride_hash(p) 0u
#define raw_lv_is_enabled() 0
#else
static unsigned size=1;
#endif
static int send_data(unsigned h, void *p, unsigned n,unsigned all,unsigned a,unsigned b,unsigned c){
    assert(p && n==all && !h && !a && !b && !c);
    sends++;
    return fail;
}
static int reply(unsigned h, struct ptp_msg *r){return r->id;}
#ifdef JP_QUEUE
""" + stream + wait + dispose + """
int main(void){
    struct ptp_context ctx={0,send_data,reply};
    unsigned key, part;
    jp_grants[0]=(void *)(uintptr_t)1234;
    jp_out[0][0]=100; jp_out[0][1]=200; jp_out[0][2]=16; jp_out[0][3]=12;
#ifdef JP_ROLL
    key=0x52340200u; part=key;
#else
    key=0x52340100u; part=key+1;
#endif
    assert(stream(0,&ctx,0,1,0,key,0,6,0,0)==PTP_RC_OK && jp_sent==1);
    fail=1;
    assert(stream(0,&ctx,0,1,0,part,1,6,0,0)==PTP_RC_GeneralError);
    assert(jp_sent==1 && sends==2 && jp_send_uncertain);
    fail=0;
    assert(stream(0,&ctx,0,1,0,part,1,6,0,0)==PTP_RC_GeneralError && sends==2);
    assert(!jp_wait_slot(0) && !jp_wait_slot(2));
    assert(!jp_dispose() && pinned && !cleanups && !frees && jp_grants[0]);
#ifdef JP_ROLL
    assert(jr.io_error==JP_RELEASE && !jp_stop);
#endif
    /* Independent session with confirmed sends can release its grants. */
    pinned=jp_send_uncertain=0;
    assert(jp_dispose() && cleanups==1 && frees==1 && !jp_grants[0] && !jp_verified);
    puts("4K strip send failure, retry, producer stop and grant ownership passed");
}
""")


def stereo_program():
    folder = modules/'raw_video/mlv_lite'
    src = (folder/'fhd_lj.h').read_text()
    defs = '\n'.join(re.findall(r'^#define LJ_AUD_.*$', src, re.M))
    audio = src[src.index('static inline uint8_t *lj_aud_ptr'):src.index('static void lj_save_log(')]
    audio = audio.replace('(uint8_t *)((lj_aud_base + 64u + count % LJ_AUD_CAP) | 0x40000000)',
                          'ring+lj_aud_base+64u+count%LJ_AUD_CAP')
    audio = audio.replace('(void *)(uintptr_t)(src | 0x40000000)', '((uint8_t *)dma)+src')
    audio = "#define usb_running 0\n#define usb_emit(...) 0\n" + audio
    audio = audio.replace('#include "lj_stereo.h"', (folder/'lj_stereo.h').read_text())
    test = (folder/'tests/lj_stereo.c').read_text()
    test = test.replace('#include "pcm_monitor.h"', f'#include "{folder / "pcm_monitor.h"}"')
    return common + defs + '\n' + test.replace('#include "audio_parts.h"', audio)


def audio_drain():
    src = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    callbacks = src[src.index('static volatile unsigned lj_aud_inflight;'):src.index('static void lj_aud_stop_cb')]
    run(common + """
static unsigned lj_aud_take, lj_aud_idle_cbs, received, waits;
#define cli() 0u
#define sei(x) ((void)(x))
static void lj_aud_receive(unsigned obj);
static void msleep(int ms);
""" + callbacks + """
static void lj_aud_receive(unsigned obj) {
    assert(obj==42 && lj_aud_inflight==1);
    received++;
}
static void msleep(int ms) {
    assert(ms==1 && !lj_aud_take && !waits++);
    lj_aud_rec_cb(0,0);
    lj_aud_inflight--;
}
int main(void) {
    lj_aud_take=1;
    lj_aud_rec_cb(0,42);
    assert(!lj_aud_inflight);
    lj_aud_inflight=1;
    lj_aud_stop();
    assert(!lj_aud_inflight && received==1 && lj_aud_idle_cbs==1 && waits==1);
    puts("PCM stop waits for admitted callback and rejects late callback");
}
""")


def audio_gap():
    src = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    code = src[src.index('/* src 0: silence */'):src.index('static volatile uint32_t lj_aud_take')]
    code += src[src.index('static void lj_aud_receive('):src.index('/* Close admission before draining')]
    code = code.replace('(void *)(uintptr_t)(src | 0x40000000)', '(source + src)')
    run(common + r"""
#include <string.h>
#define MIN(a,b) ((a)<(b)?(a):(b))
#define LJ_AUD_CAP 1024u
#define LJ_AUD_BPS 192u
#define LJ_AUD_CH 2u
static uint8_t ring[LJ_AUD_CAP], source[65536];
static uint8_t *lj_aud_ptr(unsigned p) { return ring+p%LJ_AUD_CAP; }
static unsigned lj_aud_wpos, lj_aud_rpos, lj_aud_drop, lj_aud_gap, lj_aud_cbs, lj_aud_t0_valid;
static uint64_t lj_aud_bytes_in, lj_aud_t0;
static unsigned lj_aud_base=1, reg[4];
#define LJ_W(a) reg[((a)-0xd4)/4]
#define get_us_clock() 1ull
""" + code + r"""
int main(void) {
    unsigned in=4, at=0, silent=0;
    for (unsigned i=0;i<sizeof(source);i++) source[i]=1+i%251;
    /* Blocks of 96 bytes. The writer stands still for a while, twice. */
    for (unsigned i=0;i<300;i++) {
        reg[0]=in; reg[1]=60; reg[2]=in+60; reg[3]=36;
        lj_aud_receive(0);
        in+=96;
        assert(lj_aud_wpos-lj_aud_rpos<=LJ_AUD_CAP-64);
        if ((i>20 && i<60) || (i>150 && i<155)) continue;
        while (lj_aud_rpos!=lj_aud_wpos) {
            uint8_t v=*lj_aud_ptr(lj_aud_rpos++);
            /* each byte is the right one for its time, or silence */
            assert(!v || v==source[4+at]);
            silent+=!v; at++;
        }
    }
    assert(lj_aud_drop && !lj_aud_gap && silent && at==in-4 && silent<at/2);
    puts("PCM overflow leaves silence and later sound stays in sync");
}
""")


def audio_transition():
    src=(modules/'raw_video/mlv_lite/fhd_lj.h').read_text()
    init=src[src.index('static int lj_aud_start(void)'):src.index('    int (*music_mode)')]
    reserve=src[src.index('    lj_aud_base = 0;'):src.index('    /* The first-job grants')]
    settle=src[src.index('    uint32_t audio_start=rp_now();'):src.index('    uint32_t lead_start=')]
    settle+=src[src.index('    if (audio_active)'):src.index('    rp_mark(RP_AUDIO)')]
    assert src.index('int audio_active =') < src.index('int primed = lj_prime_ring()') < src.index('    if (audio_active)')
    buf='\n'.join(re.findall(r'^#define LJ_AUD_(?:CH|BUF|RESERVE) .*$',src,re.M))
    run(common+buf+"""
#define rp_now() 0u
#define rp_elapsed(tag,start) ((void)(start))
static unsigned lj_prewrite, lj_aud_inflight;
static unsigned lj_aud_on=1, lj_aud_base, lj_aud_take, lj_aud_cbs, lj_aud_settle_ms;
static unsigned lj_aud_wpos, lj_aud_rpos, lj_aud_drop, lj_aud_gap, lj_aud_stop_seen;
#define lj_aud_stop() (lj_aud_take=0)
static unsigned lj_aud_bytes_in, lj_aud_t0, lj_aud_t0_valid, lj_aud_skip_left;
static unsigned lj_aud_frames, lj_aud_started_write, lj_aud_err, lj_aud_bytes_out;
static unsigned lj_aud_offset_us, out_audio_ch_dead, out_audio_ch, sound_display=1;
static unsigned lj_area_start[2]={4096,1u<<26}, lj_area_end[2], ticks, callbacks, cancel;
static struct pcm_monitor { unsigned enabled; } sound_meter,sound_right;
static unsigned sound_channels,lj_nareas=1;
#define stereo_begin() 0
#define get_ms_clock() ticks
#define lj_start_requested() (!cancel || ticks<cancel)
static void msleep(unsigned ms) {
    ticks+=ms;
    if (callbacks && lj_aud_take) {
        lj_aud_cbs++;
        if (callbacks==2) { lj_aud_wpos+=48000; lj_aud_t0_valid=1; }
    }
}
"""+init+"""
    assert(0); /* stream already started */
    return 0;
}
static void take(unsigned sound,unsigned ram,unsigned deliver,unsigned stop)
{
    out_audio_ch=sound;
    lj_area_end[0]=20u<<20;
    ticks=0; callbacks=deliver; cancel=stop;
"""+reserve+settle+"""
    lj_aud_take=0;
}
int main(void)
{
    take(1,0,1,0);
    assert(!lj_aud_wpos && !lj_aud_bytes_in && !lj_aud_t0 && !lj_aud_t0_valid &&
           !lj_aud_skip_left && !lj_aud_offset_us);
    assert(ticks==40 && lj_aud_cbs==2 && lj_aud_base==(20u<<20)-LJ_AUD_BUF);
    lj_aud_wpos=lj_aud_bytes_in=lj_aud_t0=lj_aud_t0_valid=lj_aud_skip_left=lj_aud_offset_us=1;
    take(0,0,0,0);
    assert(!lj_aud_wpos && !lj_aud_bytes_in && !lj_aud_t0 && !lj_aud_t0_valid);
    assert(!lj_aud_skip_left && !lj_aud_offset_us);
    assert(!ticks && !lj_aud_settle_ms && !out_audio_ch_dead && lj_aud_err==0x20);
    assert(!lj_aud_base && lj_area_end[0]==(20u<<20) && !sound_meter.enabled);
    take(0,1,0,0);
    assert(!ticks && !lj_aud_base);
    take(1,0,0,60);
    assert(ticks==60 && !out_audio_ch_dead);
    take(1,0,0,0);
    assert(ticks==1500 && out_audio_ch_dead && lj_aud_err==0x40);
    take(1,0,1,0);
    assert(ticks==40 && !out_audio_ch_dead && !lj_aud_err);
    take(1,0,2,0);
    assert(ticks==20 && lj_aud_cbs==1 && lj_aud_wpos==48000);
    lj_prewrite=1;
    take(1,0,2,0);
    assert(ticks==40 && lj_aud_cbs==2);
    lj_prewrite=0; lj_aud_inflight=1;
    take(1,0,2,0);
    assert(ticks==40 && lj_aud_cbs==2);
    lj_nareas=2;lj_area_end[1]=110u<<20;
    take(2,0,0,0);
    assert(lj_aud_base==(110u<<20)-2*LJ_AUD_BUF && lj_area_end[0]==(20u<<20));
    lj_nareas=1;
    take(2,0,0,0);
    assert(lj_aud_base==(20u<<20)-2*LJ_AUD_BUF);
    puts("LJ92: persistent audio stream, silent pool, RAM, cancel, timeout and reuse passed");
}
""")


def heartbeat():
    src=(modules/'raw_video/mlv_lite/fhd_lj.h').read_text()
    assert 'lj_hb_start(rp_on && !ram);' in src
    body=src[src.index('static volatile int lj_hb_run'):src.index('static inline void lj_hb_mark')]
    run(common+"""
#define LJ_WL_N 40
#include <string.h>
#define RP_LIMIT 384
#define get_current_task_id() 42
#define get_task_info_by_id(...) (-1)
#define get_us_clock() 0u
static int lj_writing;
""" + f'#include "{modules / "raw_video/mlv_lite/lj_wait.h"}"\n' + """
static unsigned starts, sleeps;
#define get_ms_clock() 50u
#define task_create(name,p,s,fn,arg) do { (void)fn; starts++; } while(0)
#define msleep(x) do { sleeps++; lj_hb_alive[0]=lj_hb_alive[1]=0; } while(0)
"""+body+"""
int main(void)
{
    (void)lj_wl_hb;
    lj_hb_start(0);
    lj_hb_stop();
    assert(!starts && !sleeps && !lj_hb_enabled);
    lj_hb_start(1);
    assert(starts==2 && lj_hb_enabled && lj_hb_run && lj_wait.writer==42);
    lj_hb_stop();
    assert(sleeps==1 && !lj_hb_run && lj_hb_enabled && lj_wait_ready);
    lj_hb_alive[0]=1;
    lj_hb_start(1);
    lj_hb_stop();
    assert(!lj_hb_enabled && starts==2 && sleeps==1);
    puts("LJ92: diagnostic wakeups gated, stopped and previous-task guard passed");
}
""")


def writer_intervals():
    src=(modules/'raw_video/mlv_lite/fhd_lj.h').read_text()
    body=src[src.index('static uint32_t lj_wr_last_end'):src.index('static int lj_write_run')]
    run(common+"""
enum { RP_writer_backlog_gap, RP_writer_empty_gap };
static uint64_t total[2];
static unsigned counts[2];
static void rp_add(unsigned key, unsigned us) { total[key]+=us; counts[key]++; }
"""+body+"""
int main(void)
{
    /* The first call may finish at exactly zero on clock wrap. */
    lj_write_interval(UINT32_MAX-50,UINT32_MAX-20,0);
    assert(!counts[0] && !counts[1]);
    lj_write_interval(95,100,200);
    assert(total[0]==5 && total[1]==95);
    /* Already queued when the writer finished the previous batch. */
    lj_write_interval(150,245,300);
    assert(total[0]==50 && total[1]==95);
    lj_write_interval(350,350,UINT32_MAX-19);
    lj_write_interval(UINT32_MAX-9,20,100);
    assert(total[0]==80 && total[1]==155);
    assert(counts[0]==4 && counts[1]==4 && lj_wr_calls==5);
    assert(lj_wr_idle_q_us==80);
    puts("LJ92: busy/empty write gaps, first call and clock wrap passed");
}
""")


def writer_limit():
    src = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    start = src.index('int wrote_ok = 0;', src.index('/* v16: drain'))
    body = src[start:src.index('if (out.chunk != chunk)',start)]
    run(common + """
#define disk 1
#define RESERVE_BYTES (8ull<<20)
#define get_us_clock() 0u
#define lj_hb_mark() ((void)0)
#define lj_wlog(...) ((void)tw)
#define clip_frame(...) ((void)written)
#define review_written(...) ((void)0)
#define budget_note(...) ((void)0)
struct lj_record { unsigned frame; } lj_q[4];
#define LJ_QMAX 4
#define lj_write_run(o,t,n,f,k,limit) (calls++, *(k)=2, 1)
int main(void)
{
    uint64_t total_written=5ull<<30;
    for (int delta=-1;delta<=1;delta++)
    {
        struct { uint64_t written; int ok,chunk; } out={123,1,0};
        int chunk=0; uint64_t before=123;
#define header_bytes() 52u
        uint64_t free_bytes=total_written+out.written+RESERVE_BYTES+(16<<20)+delta;
        unsigned calls=0, failures=0, saved=0, ml_rec_request=1;
        uint32_t t=UINT32_MAX, lj_qhead=1;
        int k=0;
""" + body + """
        assert(k==2 && calls==(delta>0) && saved==2*calls);
        assert(ml_rec_request==calls && out.ok==calls && failures==!calls);
    }
    puts("LJ92: card reserve boundary, stop and queue wrap passed");
}
""")


def encoder_signal():
    src = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    i = src.index('lj_captured = f;', src.index('static void lj_capture_task'))
    block = src[i:src.index('\n    }', i)]
    run(common + """
enum { RP_CAPTURE_ONLY=1 };
static unsigned lj_captured,lj_encoded_next,rp_mode,wakes;
#define give_semaphore(sem) do {assert(lj_captured==f); wakes++;} while (0)
static void publish(unsigned f)
{
""" + block + """
}
int main(void)
{
    for(unsigned depth=0;depth<6;depth++)
    {
        lj_encoded_next=40;
        wakes=0;
        publish(41+depth);
        assert(wakes==(depth==0));
    }
    lj_encoded_next=46;
    publish(47); assert(wakes==1);
    rp_mode=RP_CAPTURE_ONLY;
    publish(48); assert(lj_encoded_next==48 && wakes==1);
    puts("LJ92 encoder signal: empty, backlog, resume and capture-only passed");
}
""")


def publication():
    folder = modules / 'raw_video/mlv_lite'
    src = (folder / 'fhd_lj.h').read_text()
    defs = '\n'.join(re.findall(r'^#define LJ_(?:ATTEMPTS|EMPTY|QMAX) .*$', src, re.M))
    task = src[src.index('static void lj_encoder_task'):src.index('static void lj_capture_task')]
    # Widen simulated DMA addresses for a 64-bit host. Use word-aligned fake JPEGs.
    task = task.replace('(volatile uint8_t *)', '(volatile uint8_t *)(uintptr_t)')
    run(common + defs + f'\n#include "{folder / "fhd_lj_verify.h"}"\n' + """
#define MAX(a,b) ((a)>(b)?(a):(b))
static unsigned waits, clock_us, lj_qtail;
static int take_semaphore(unsigned sem, int ms)
{
    assert(sem==2 && ms==20 && waits<4);
    if (++waits==1) return 0; /* stale signal */
    clock_us+=20000;
    if (waits==4) { lj_qtail++; return 0; }
    return -1;
}
#define msleep(t) assert(0)
#define get_us_clock() clock_us
#include <stdlib.h>
#include <string.h>
#define get_ms_clock() 0u
static int FIO_WriteFile(FILE *file, const char *data, int n) { assert(0); return n; }
#define get_task_info_by_id(...) (-1)
""" + f'#include "{folder / "fhd_profile.h"}"\n' + """
static int lj_writing;
static unsigned lj_auto_mode, lj_event;
#define pre_event(...) 0
#define strip 0
#define review_sample(...) ((void)0)
static struct { unsigned mode; } lj_meter;
static int ml_rec_request=1;
#define RAW_ARMED 3
#define LJ_RUN_MAX 6
static unsigned lj_cap_run=1, lj_cap_alive=1, offers, offered_frame;
#define meter_offer(d,p,v,t,c) do { assert(lj_encoded_next==f && lj_qhead>0); offered_frame=f; offers++; } while(0)
static unsigned lj_enc_alive, lj_engine_dead, lj_huff_error, lj_enc_run, lj_encoded_next;
static unsigned lj_cap_sem, lj_writer_sem=1, writer_wakes;
#define give_semaphore(s) do { assert((s)==1 && lj_qhead-lj_qtail==1); writer_wakes++; } while(0)
static unsigned lj_captured, lj_qhead, lj_alloc_pos, lj_q_max, lj_space_sem;
static unsigned lj_published[LJ_QMAX];
static unsigned lj_stats[8], lj_alloc_wait_us, lj_alloc_wait_max_us, lj_changed_count;
static unsigned lj_enc_us_total, lj_enc_us_max, lj_unpack_us_total, lj_unpack_us_max;
static unsigned lj_cbr_us_total, lj_cbr_us_max, lj_stop_us_total, lj_stop_us_max;
static unsigned lj_last_unpack_us, lj_last_cbr_us, lj_last_stop_us;
static unsigned lj_ring[1], lj_tick[1], lj_ok[1]={1}, lj_nring=1, lj_verify=1;
static struct { unsigned hdr, addr, size, end, frame, tick; } lj_q[LJ_QMAX];
static struct lj_samples lj_source[1], simulated;
static struct lj_history lj_history[2];
#define lj_sample(slot,window) simulated
static unsigned drain, allocations, lj_queue_waits, lj_room_waits;
static unsigned lj_alloc(unsigned *out)
{
    allocations++;
    if (lj_space_sem && lj_qtail==1) return 0;
    if (drain) { drain=0; lj_qtail=lj_qhead; return 0; }
    *out=4096;
    return 32;
}
static int attempts;
static unsigned lj_encode(unsigned in,unsigned out,unsigned *us,struct lj_trace *j)
{
    attempts++;
    assert(!!j == lj_verify);
    simulated.word[4] = lj_encoded_next == 0 || lj_encoded_next == 2;
    if (lj_encoded_next == 3) lj_engine_dead=1;
    if (lj_encoded_next == 1 && j->attempt==1) return 0;
    return lj_engine_dead ? 0 : 1024;
}
""" + task + """
static void frame(void) { lj_captured++; lj_encoder_task(NULL); assert(!lj_enc_alive); }
int main(void)
{
    (void)lj_pad_wait; (void)lj_wait_sample;
    rp_request(1);
    assert(rp_begin());
    rp_mark(RP_TASKS);
    rp_sample_now(0,0,0,0,0,0,0);
    lj_meter.mode=2;
    frame();
    assert(!offers);
    assert(attempts==1 && lj_qhead==0 && lj_changed_count==1 && lj_stats[3]==1);
    frame();
    assert(offers==1 && offered_frame==1);
    assert(attempts==3 && lj_qhead==1 && lj_q[0].frame==1 && lj_stats[2]==1);
    assert(lj_history[0].count==1 && lj_history[1].count==2);
    drain=1;
    lj_verify=0;
    lj_meter.mode=0;
    frame();
    assert(offers==1);
    lj_meter.mode=2;
    assert(writer_wakes==2 && allocations==4 && lj_qtail==1 && lj_published[1]==clock_us);
    assert(lj_qhead==2 && lj_q[1].frame==2 && lj_history[0].count==1);
    lj_verify=1;
    lj_space_sem=2;
    frame();
    assert(lj_queue_waits==0 && lj_room_waits==1);
    assert(allocations==6 && waits==4 && lj_stats[6]==4 && lj_qtail==2);
    assert(offers==1);
    assert(lj_engine_dead && lj_encoded_next==3 && lj_qhead==2);
    assert(lj_alloc_pos==5120 && lj_alloc_wait_us==60000 && !lj_enc_us_total);
    assert(!lj_unpack_us_total && !lj_cbr_us_total && !lj_stop_us_total);
    assert(rp->ne==2 && rp->attempts==5 && rp->failed_attempts==2);
    assert(rp->failures[0].frame==1 && rp->failures[0].attempt==1);
    assert(rp->failures[1].frame==3 && rp->failures[1].attempt==1);
    /* A new blocked frame at the descriptor limit counts once even
     * across multiple semaphore timeouts. */
    lj_qtail=1;
    lj_qhead=lj_qtail+LJ_QMAX;
    lj_engine_dead=waits=0;
    lj_encoder_task(NULL);
    assert(waits==4 && lj_queue_waits==1 && lj_room_waits==1);
    rp_end();
    rp_dump(NULL);
    puts("LJ92: changed slot dropped, reuse, retry, disabled checks and dead-engine pin passed");
}
""")


def properties():
    src = (modules / 'lua/lua_property.c').read_text()
    functions = src[src.index('struct msg_queue * lua_prop_queue'):src.index('static void lua_register_prop_handler')]
    # DryOS passes a 32-bit pointer. Keep the host pointer intact in the mock.
    functions = functions.replace('(uint32_t)msg', '(uintptr_t)msg')
    run(common + """
#include <stdlib.h>
#include <string.h>
#define MIN(a,b) ((a)<(b)?(a):(b))
#define ASSERT assert
#define TASK_LOOP for (int step=0;step<1;step++)
#define LUA_REGISTRYINDEX 0
#define LUA_TFUNCTION 1
typedef int lua_State;
struct semaphore { int id; };
struct msg_queue { void *slot; };
static struct msg_queue q;
static int live, fail, attempts, posts, timeout;
static uint32_t integer;
static char text[256];
static void *allocate(size_t size){
    attempts++;
    if (fail) return NULL;
    live++;
    return malloc(size);
}
static void release(void *ptr){assert(ptr && live>0); live--; free(ptr);}
#define malloc allocate
#define free release
#define msg_queue_create(name,n) (&q)
static int msg_queue_post(struct msg_queue *queue, uintptr_t value){
    posts++;
    if (queue->slot) return -1;
    queue->slot=(void *)value;
    return 0;
}
#define msg_queue_receive(queue,dest,t) (*(dest)=(queue)->slot,(queue)->slot=NULL,0)
#define lua_take_semaphore(L,t,s) ((void)(L),*(s)=(struct semaphore *)&q,timeout)
#define give_semaphore(s) ((void)(s))
static int lua_rawgeti(lua_State *L, int idx, int ref){return LUA_TFUNCTION;}
#define lua_pushinteger(L,x) (integer=(x))
#define lua_pushstring(L,x) strcpy(text,(x))
#define docall(L,n,r) 0
#define lua_tostring(L,i) ""
#define lua_save_last_error(L) ((void)0)
""" + functions + """
int main(void)
{
    struct lua_prop handler = {.prop_id=42};
    prop_handlers=&handler;
    unsigned char data[300];
    memset(data,'a',sizeof(data));
    lua_prophandler(42,NULL,data,1);
    assert(!attempts);
    lua_prop_queue=&q;
    lua_prophandler(42,NULL,NULL,1);
    assert(!attempts);
    fail=1;
    lua_prophandler(42,NULL,data,1);
    assert(attempts==1 && !posts && !live);
    fail=0;
    lua_prophandler(42,NULL,data,sizeof(data));
    memset(data,'b',sizeof(data));
    for (int i=0;i<1000;i++) lua_prophandler(42,NULL,data,5);
    assert(live==1 && posts==1001);
    lua_prop_task(0);
    assert(!live && strlen(text)==255 && text[0]=='a' && text[254]=='a');
    uint32_t expected[]={0,0x62,0x6262,0x6262,0x62626262};
    for (unsigned i=0;i<=4;i++){
        integer=UINT32_MAX;
        lua_prophandler(42,NULL,i?data:NULL,i);
        lua_prop_task(0);
        assert(integer==expected[i] && !live);
    }
    lua_prophandler(43,NULL,data,1);
    lua_prop_task(0);
    timeout=1;
    lua_prophandler(42,NULL,data,1);
    lua_prop_task(0);
    assert(!live && !q.slot);
    puts("Lua: allocation failure, saturation, delivery, no handler and timeout passed");
}
""")


def recovery_request():
    source = (modules.parent / 'src/property.c').read_text()
    start = source.index('int ml_5d4_recovery_request(void)')
    function = source[start:source.index('#endif', start)]
    run(common + """
#define PROP_REBOOT 0x80010003u
static unsigned len, calls;
static unsigned prop_get_prop_len(unsigned id) {assert(id==PROP_REBOOT); return len;}
void _prop_request_change(unsigned id, const void *value, size_t size)
{
    assert(id==PROP_REBOOT && size==4 && *(const uint32_t *)value==0);
    calls++;
}
""" + function + """
int main(void)
{
    len=8; assert(!ml_5d4_recovery_request() && !calls);
    len=4; assert(ml_5d4_recovery_request() && calls==1);
    assert(!ml_5d4_recovery_request() && calls==1);
    puts("Reboot property length, payload and one-shot checks passed");
}
""")


def request_guard(src):
    return """
#define REMOTE_TAKE_REQUEST 2
static int session_active, inject_rec, locked, profiles, usb_pending;
static uint32_t cli(void)
{
    assert(!locked);
    if (inject_rec) ml_rec_request=1;
    locked=1;
    return 42;
}
static void sei(uint32_t state) { assert(locked && state==42); locked=0; }
static void rp_request(int remote) { assert(locked && remote); profiles++; }
""" + src[src.index('static int claim_test_request'):src.index('static void ram_test_request')]


def worker_lifetime():
    src = (modules / 'raw_video/mlv_lite/fhd_lj.h').read_text()
    start = src.index('static int lj_start_workers(')
    launch = src[start:src.index('\n}', start) + 2]
    stop = src[src.index('        if (!recording && lj_cap_run)'):src.index('        if (srm_held && srm_pending()')]
    run(common + """
static int lj_cap_run, lj_cap_alive, lj_enc_run, lj_enc_alive, fail, calls;
static int recording, ram=1, armed;
static struct { int ok; } out;
static void lj_aud_stop(void) { assert(0); }
static void lj_encoder_task(void *unused) { (void)unused; }
static void lj_capture_task(void *unused) { (void)unused; }
static int task_create_optional(const char *name, int pri, int stack, void (*entry)(void *), void *arg)
{
    assert(entry == lj_encoder_task ? lj_enc_alive : lj_cap_alive);
    return ++calls != fail;
}
""" + launch + """
static void stop_step(void) {
""" + stop + """
}
int main(void)
{
    assert(lj_start_workers(1));
    stop_step();
    assert(!lj_cap_run && lj_enc_run && lj_enc_alive && lj_cap_alive);
    lj_cap_alive = 0;
    stop_step();
    assert(!lj_enc_run && lj_enc_alive);
    lj_enc_alive = 0;
    fail=1;calls=0;
    assert(!lj_start_workers(1) && calls==1 && !lj_enc_alive && !lj_cap_alive);
    stop_step();
    fail=2;calls=0;
    assert(!lj_start_workers(1) && lj_enc_alive && !lj_cap_alive);
    stop_step();
    assert(!lj_enc_run && lj_enc_alive);
    lj_enc_alive=0;fail=0;calls=0;
    assert(lj_start_workers(0) && calls==1 && lj_cap_alive && !lj_enc_alive);
    puts("LJ92 worker admission, delayed dispatch, stop handoff and allocation failure passed");
}
""")


def ram_modes():
    folder=modules/'raw_video/mlv_lite'
    system=(folder/'mlv_lite_5d4.c').read_text()
    ready = system[system.index('static int ram_test_ready'):system.index('static int claim_test_request')]
    actions = system[system.index('static void ram_test_request'):system.index('/* Only the existing ML-only recorder')]
    menu = ready + request_guard(system) + actions
    src=(folder/'fhd_lj.h').read_text()
    begin=src.index('        int recording = raw4k_enabled',src.index('static void record_lj_session'))
    loop=src[begin:src.index('        if (armed)',begin)]
    run(common + """
#define RAW_TEST_CAPTURE 4
#define RAW_TEST_ENCODE 5
static int task_running=1,raw_lossless=1,raw_sound,RECORDING,history_choice,ml_rec_request;
static int idle=1,geometry=1;
#define lj_lv_restart_allowed() idle
#define lj_geom_ready() geometry
#define NotifyBox(...) ((void)0)
static unsigned ticks;
static void msleep(unsigned ms) { ticks+=ms; }
#define get_ms_clock() ticks
""" + menu + """
static int ram=1, raw4k_enabled=1, lv=1, RECORDING_H264;
static int lj_cap_run,lj_cap_alive,lj_enc_run,lj_enc_alive;
static int srm_held=1,srm_pending_seen,pending;
static int armed;
static struct { int ok; } out;
#define srm_pending() pending
#define movie_is_fhd25() 1
#define lj_aud_stop() assert(0)
#define clip_poll() assert(0)
#define rp_now() 0
#define rp_elapsed(key,start) ((void)(start))
static unsigned lj_qtail,lj_qhead,lj_space_sem=1,wakes;
#define LJ_QMAX 4
#define give_semaphore(s) do {wakes++;} while(0)
static struct {unsigned end,hdr;} lj_q[4];
static struct {unsigned released;} profile,*rp=&profile;
static void run_test(void)
{
    uint32_t osd_start_ms=ticks;
    lj_enc_run=lj_cap_run=1;
    for (int count=0;count<2010;count++)
    {
""" + loop + """
        assert(0);
    }
    assert(!lj_cap_run && !lj_enc_run && !ml_rec_request);
}
int main(void)
{
    raw_sound=1; capture_bench(1); assert(!ml_rec_request);
    raw_sound=0; history_choice=1; encode_bench(1); assert(!ml_rec_request);
    history_choice=0; geometry=0; encode_bench(1); assert(!ml_rec_request);
    geometry=1; raw_lossless=2; capture_bench(1); assert(!ml_rec_request);
    raw_lossless=1; RECORDING=1; encode_bench(1); assert(!ml_rec_request);
    RECORDING=0; inject_rec=1; capture_bench(1);
    assert(ml_rec_request==1 && !locked && !profiles);
    inject_rec=0; ml_rec_request=0; capture_bench(1); assert(ml_rec_request==RAW_TEST_CAPTURE);
    encode_bench(1); assert(ml_rec_request==RAW_TEST_CAPTURE);
    ticks=UINT32_MAX-49;
    run_test();
    assert(ticks==9950);
    encode_bench(1); assert(ml_rec_request==RAW_TEST_ENCODE);
    lj_qtail=UINT32_MAX; lj_qhead=1;
    lj_q[3].end=22; lj_q[3].hdr=2;
    lj_q[0].end=100; lj_q[0].hdr=60;
    pending=1;
    run_test();
    assert(lj_qtail==1 && wakes==2 && profile.released==60 && srm_pending_seen==1);
    puts("RAM-only menu guards, 10s stop, FIFO wrap and SRM cancellation passed");
}
""")


def remote():
    folder = modules / 'raw_video/mlv_lite'
    src = (folder / 'mlv_lite_5d4.c').read_text()
    callback = src[src.index('ml_cbr_action mlv_lite_5d4_remote'):src.index('static void lj_lv_auto_restart')]
    cap = (folder / 'fhd_lj.h').read_text()
    deadline = cap[cap.index('    uint32_t capture_start ='):cap.index('        if (f >= lj_encoded_next + lj_nring)')]
    run(common + f'#include "{folder / "take_tools.h"}"\n#include "{modules / "usbplus/remote.h"}"\n' + """
typedef enum { ML_CBR_STOP, ML_CBR_CONTINUE } ml_cbr_action;
static int task_running=1, raw4k_enabled=1, raw_lossless=1;
static int *raw_video_enabled_ptr=&raw4k_enabled, *raw_lossless_ptr=&raw_lossless;
static int ml_rec_request, RECORDING, lj_verify_menu, raw_sound;
""" + request_guard(src) + """
static int ready, menu, geometry, space, lj_cap_run=1, RECORDING_H264, lj_canon_conflict;
static unsigned lj_stats[8]={0,0,0,1};
static struct take_policy policy={0,1,1,0};
static int gui_menu_shown(void) {return menu;}
static int lj_lv_restart_allowed(void) {return ready;}
static int lj_geom_ready(void) {return geometry;}
static int raw_card(void) {return 0;}
static uint64_t card_free_bytes(int card) {return (uint64_t)space << 30;}
static uint32_t ticks=0xfffffff0;
static uint32_t get_ms_clock(void) {return ticks++;}
""" + callback + """
static unsigned call(unsigned action)
{
    struct remote_raw r = { .action=action };
    mlv_lite_5d4_remote(NULL,&r);
    return r.accepted;
}
int main(void)
{
    assert(!call(TEST_STOP) && !call(TEST_TAKE));
    assert(call(VERIFY_ON) && lj_verify_menu && call(SOUND_OFF) && !raw_sound);
    ready=1; assert(!call(TEST_TAKE));
    geometry=1; assert(!call(TEST_TAKE));
    space=3; raw_lossless=2; assert(!call(TEST_TAKE));
    raw_lossless=1; RECORDING=1; assert(!call(TEST_TAKE));
    RECORDING=0; menu=1; assert(!call(TEST_TAKE));
    menu=0; inject_rec=1;
    assert(!call(TEST_TAKE) && ml_rec_request==1 && !profiles && !locked);
    assert(!call(TEST_STOP) && ml_rec_request==1 && !locked);
    inject_rec=0; ml_rec_request=0;
    assert(call(TEST_TAKE) && ml_rec_request == REMOTE_TAKE_REQUEST && profiles==1);
    assert(!call(TEST_TAKE) && !call(VERIFY_OFF) && call(TEST_STOP));
    assert(!ml_rec_request);
    assert(call(TEST_TAKE));
""" + deadline + """
        assert((uint32_t)(ticks - capture_start) <= REMOTE_TAKE_MS);
    }
    assert(!ml_rec_request && (uint32_t)(ticks - capture_start)==REMOTE_TAKE_MS+1);
    assert(call(TEST_TAKE));
    RECORDING_H264=1;
    {
""" + deadline + """
            assert(0);
        }
    }
    assert(lj_canon_conflict && !ml_rec_request);
    puts("Remote RAW guards, timed stop, external Canon start and explicit stop passed");
}
""")


common = '#include <stdint.h>\n#include <stdio.h>\n#include <assert.h>\n'
if __name__ == '__main__':
    formatter = Path(__file__).resolve().parent / 'tests' / 'unsigned_host.c'
    run(f'#include "{formatter}"\n')
    run(common + f'#include "{modules / "raw_video/mlv_lite/take_tools.h"}"\n' + """
int main(void) {
    assert(take_audio(0,0,0,0,32)==TA_OFF);
    assert(take_audio(1,400,0,0,128)==TA_MISSING);
    assert(take_audio(1,400,400,0,0)==TA_MATCH);
    assert(take_audio(1,400,400,0,1)==TA_PAD);
    assert(take_audio(1,400,400,1,0)==TA_INCOMPLETE);
    assert(take_audio(1,400,396,0,0)==TA_INCOMPLETE);
    assert(take_audio(1,400,400,0,256)==TA_INCOMPLETE);
    assert(take_kbps(6150000000ULL,0,100000000)==61500);
    assert(take_kbps(1,0,0)==0);
    puts("Clip throughput, PCM length, silence, gaps and dropped callbacks passed");
}
""")
    recorder_stack()
    movie_button()
    dma_ownership()
    capture_worker()
    jpeg_completion()
    allocator()
    prime_paths()
    first_frame()
    standby_phase()
    launch_phase()
    raw_ownership()
    startup()
    publication()
    encoder_signal()
    audio_transition()
    exposure_samples()
    menu_handoff()
    audio_alignment()
    audio_endpoint()
    audio_split()
    strip_send_ownership()
    split_final_status()
    video_short_write()
    uncompressed_short_write()
    audio_drain()
    audio_gap()
    run(stereo_program())
    heartbeat()
    writer_intervals()
    writer_limit()
    worker_lifetime()
    ram_modes()
    remote()
    recovery_request()
    properties()
