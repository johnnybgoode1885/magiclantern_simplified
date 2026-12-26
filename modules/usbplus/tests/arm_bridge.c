/* ARM-only test process. Link copies of the actual production objects with
 * local DryOS substitutes. No device, card image, ROM, or host paths. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include "../../rawusb/rawusb.h"

typedef uint32_t u32;
#include "../usb_only.h"
static unsigned cli(void) { return 0; }
static void sei(unsigned irq) { (void)irq; }
#include "../../../src/fio-usb-guard.h"
void fixture_usb_notify(void *data);
#define CAP ((6u << 20) + 128u)
static __attribute__((noreturn)) void finish(int status)
{
    register int r0 asm("r0") = status;
    register int r7 asm("r7") = 1;
    asm volatile("svc 0" : : "r"(r0), "r"(r7) : "memory");
    __builtin_unreachable();
}
#define CHECK(cond) do { if (!(cond)) finish(__LINE__); } while (0)
static int io(int write, void *data, unsigned n)
{
    while (n) {
        register int r0 asm("r0") = write;
        register void *r1 asm("r1") = data;
        register unsigned r2 asm("r2") = n;
        register int r7 asm("r7") = write ? 4 : 3;
        asm volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
        if (!r0 && !write) return 0;
        CHECK(r0 > 0 && (unsigned)r0 <= n);
        data = (uint8_t *)data + r0;
        n -= r0;
    }
    return 1;
}
static uint8_t blocks[8][CAP] __attribute__((aligned(64),section(".mock_heap")));
static unsigned used;
void *__mem_malloc(size_t n, unsigned flags, const char *file, unsigned line)
{
    CHECK(n && n <= sizeof(blocks[0]));
    for (unsigned i = 0; i < 8; i++)
        if (!(used & (1u << i))) {
            used |= 1u << i;
            return blocks[i];
        }
    finish(232);
}
void __mem_free(void *p)
{
    for (unsigned i = 0; i < 8; i++)
        if (p == blocks[i]) {
            CHECK(used & (1u << i));
            used &= ~(1u << i);
            return;
        }
    finish(231);
}
struct file { char path[100]; unsigned size, pos; uint8_t bytes[CAP]; };
static struct file files[16];
static struct file *lookup(const char *name)
{
    CHECK(*name && strlen(name) < 100);
    for (unsigned i = 0; i < 16; ++i)
        if (!strcmp(files[i].path, name)) return files+i;
    return NULL;
}
struct file *FIO_OpenFile(const char *name, unsigned flags)
{
    CHECK(!fio_usb_locked);
    struct file *f = lookup(name);
    if (f) f->pos = 0;
    return f;
}
struct file *FIO_CreateFile(const char *name)
{
    CHECK(!fio_usb_locked);
    struct file *f = lookup(name);
    if (!f) for (unsigned i = 0; i < 16; i++)
        if (!files[i].path[0]) { f = files+i; break; }
    CHECK(f);
    strcpy(f->path, name);
    f->pos = f->size = 0;
    return f;
}
void FIO_CloseFile(struct file *f) { CHECK(f); }
int FIO_GetFileSize(const char *name, u32 *size)
{
    struct file *f = lookup(name);
    if (!f) return -1;
    *size = f->size;
    return 0;
}
int FIO_GetFileSize64(const char *name, uint64_t *size)
{
    u32 low;
    int r = FIO_GetFileSize(name, &low);
    if (!r) *size = low;
    return r;
}
int FIO_ReadFile(struct file *f, void *buf, unsigned n)
{
    CHECK(f && f->pos <= f->size && n <= f->size-f->pos);
    memcpy(buf, f->bytes+f->pos, n);
    f->pos += n;
    return n;
}
int FIO_WriteFile(struct file *f, const void *buf, unsigned n)
{
    CHECK(!fio_usb_locked);
    CHECK(f && f->pos <= CAP && n <= CAP-f->pos);
    memcpy(f->bytes+f->pos, buf, n);
    f->pos += n;
    if (f->pos > f->size) f->size = f->pos;
    return n;
}
int64_t FIO_SeekSkipFile(struct file *f, int64_t pos, int whence)
{
    CHECK(!whence && pos >= 0 && pos <= CAP);
    return f->pos = pos;
}
int FIO_RemoveFile(const char *name)
{
    CHECK(!fio_usb_locked);
    struct file *f = lookup(name);
    if (!f) return -1;
    f->path[0] = 0;
    return 0;
}
int FIO_RenameFile(const char *from, const char *to)
{
    CHECK(!fio_usb_locked);
    struct file *f = lookup(from);
    if (!f || lookup(to)) return -1;
    strcpy(f->path, to);
    return 0;
}
/* Exact targets of the production card rename call and VBUS read. */
__asm__(".pushsection .rename_mock,\"ax\",%progbits\n.balign 4\n.thumb\n"
        "ldr r3,1f\nbx r3\n1: .word FIO_RenameFile\n.arm\n.popsection\n");
__attribute__((section(".fio_mock"))) volatile unsigned provider = 0;
__attribute__((section(".vbus_mock"))) volatile unsigned vbus = 1;
struct card { char *letter; } cards[] = {{"A"},{"B"}};
struct card *get_ml_card(void) { return cards; }
struct card *get_card(int index) { CHECK(index == 0 || index == 1); return cards+index; }
int get_card_free_bytes(struct card *c, uint64_t *out) { *out = 12345678901ULL; return c == cards; }
unsigned is_movie_mode(void) { return 1; }
unsigned raw_5d4_write_completions(void) { return 77; }
static unsigned menu_visible;
unsigned gui_menu_shown(void) { return menu_visible; }
void gui_open_menu(void) { menu_visible = 1; }
void gui_stop_menu(void) { menu_visible = 0; }
int sensor_cleaning;
volatile unsigned ml_5d4_debug_beat = 1, ml_5d4_crash_count;
int ml_5d4_recovery_request(void) { CHECK(0); return 0; }
unsigned get_halfshutter_pressed(void) { return 0; }
void fake_simple_button(int key) { CHECK(0); }
void fixture_restart_notify(void *);
int fixture_restart_tick(unsigned);
int fixture_restart_ok(void);
void fixture_restart_setup(unsigned);
static unsigned fault, current_task=42, recorder_task=60;
static void *park_context[5];
void ml_notify_cbr(const char *event, void *data)
{
    if (!strcmp(event,USB_ONLY_EVENT)) {
        CHECK(fio_usb_locked && !fio_begin_mutation());
        fixture_usb_notify(data);
        return;
    }
    if (!strcmp(event,"5d4_raw_restart")) {
        if (fault != 16) fixture_restart_notify(data);
        return;
    }
    CHECK(!strcmp(event, "5d4_raw_test"));
}
int fps_5d4_timing(unsigned *clocks, unsigned *lines) { return 0; }
unsigned get_ms_clock(void) { static unsigned t = 200; return ++t; }
/* Defer the worker until the session yields. The upload must stay valid
 * until it returns, and creation failure must leave the bridge reusable. */
static void (*worker)(void *);
static void *worker_arg;
static unsigned fail_task;
u32 task_create(const char *name, u32 priority, u32 stack, void (*entry)(void *), void *arg)
{
    if (!strcmp(name,"raw4k_task")) {
        CHECK(!worker && priority==0x1c && stack==0x2000 && !arg);
        if (fault==17) return 5;
        worker=entry;
        return 2*(recorder_task+1);
    }
    CHECK(!worker && !strcmp(name,"usb_update") && priority==0x1d && stack==0x4000);
    if (fail_task) { fail_task=0; return 5; }
    worker=entry;
    worker_arg=arg;
    return 2;
}
void msleep(unsigned ms)
{
    if (current_task != 42 && ms==20) __builtin_longjmp(park_context,1);
    if (!worker && ms==10) {
        if (fault==18) return; /* worker never scheduled */
        current_task=recorder_task;
        int handoff=fixture_restart_tick(fault);
        CHECK(handoff>=0 && !!worker==handoff);
        if (handoff) {
            current_task=++recorder_task;
            if (!__builtin_setjmp(park_context)) {
                worker(NULL);
                CHECK(0);
            }
            worker=NULL;
            CHECK(fixture_restart_ok());
            extern int shutter_count, shutter_count_plus_lv_actuations;
            if (fault==22) shutter_count++;
            if (fault==23) shutter_count_plus_lv_actuations++;
        }
        current_task=42;
        return;
    }
    CHECK(worker && ms==10);
    worker(worker_arg);
    worker=NULL;
}
int get_current_task_id(void) { return current_task; }
void tskmon_stack_get_max(u32 id, u32 *used, u32 *remaining)
{
    CHECK(id==42);
    *used=3072;
    *remaining=1024;
}
void tskmon_stack_check(u32 id) { CHECK(id==42); }
void dcache_clean(void) {}
void icache_invalidate(void) {}
void module_unload(void *p) {}
void *module_load(const char *name) { return lookup(name); }
static void probe(u32 *out) { for (int i = 0; i < 4; i++) out[i] = 100+i; }
void *module_get_symbol(void *mod, const char *name)
{
    static unsigned abi = 1;
    if (!strcmp(name,"rawprobe_abi")) return &abi;
    if (!strcmp(name,"rawprobe_run")) return (void *)probe;
    return NULL;
}
/* Restricted formatter for the update stage, no libc file descriptors. */
int snprintf(char *dst, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap,fmt);
    unsigned i = 0;
    while (*fmt) {
        if (*fmt == '%') {
            CHECK(*++fmt == 's');
            const char *text = va_arg(ap,const char *);
            while (*text) { CHECK(i+1 < n); dst[i++] = *text++; }
            fmt++;
        } else { CHECK(i+1 < n); dst[i++] = *fmt++; }
    }
    dst[i] = 0;
    va_end(ap);
    return i;
}

struct msg { u32 id, session, tid, count, params[5]; };
static struct msg reply;
static uint8_t upload[CAP] __attribute__((section(".mock_media"),aligned(64)));
static uint8_t download[CAP];
extern int fixture_writer(unsigned, uint8_t *, unsigned);
uint64_t get_us_clock(void) { static unsigned tick; return ++tick; }
static unsigned uploaded, received, sent, expected;
static int send_data(void *handle, void *p, int n, int total, int a, int b, int c)
{
    CHECK(n > 0 && (unsigned)n <= CAP-sent && !a && !b && !c);
    if (!sent) expected = total;
    else CHECK(!total);
    memcpy(download+sent, p, n);
    sent += n;
    return 0;
}
static int recv_data(void *handle, void *p, unsigned n, void *cb, void *priv)
{
    CHECK(n && n <= uploaded-received && !cb && !priv);
    memcpy(p, upload+received, n);
    received += n;
    return 0;
}
static int send_resp(void *handle, struct msg *msg)
{
    CHECK(!worker && !reply.id && msg->session == 1 && msg->count <= 5);
    reply = *msg;
    return 0;
}
static int length(void *handle) { return uploaded; }
static void *ctx[] = { NULL, send_data, recv_data, send_resp, length, NULL, NULL, NULL };
extern int rawusb_status(void *, void *, u32, u32, u32, u32, u32, u32, u32, u32);
extern int usbstor_handle(void *, void *, u32, u32, u32, u32, u32, u32, u32, u32);
extern int files_ready;
extern volatile int usb_writes;
#include "../selector.h"
extern volatile struct usb_selector popup;
extern unsigned usb_key(unsigned key);
extern unsigned usb_raw_key(unsigned event);
extern volatile int usb_painted;
int module_translate_key(int param, int target) { CHECK(target==1); return param; }
int ml_shutdown_requested, lv, lv_paused, __recording, __recording_custom, video_mode_resolution, video_mode_fps=25;
volatile int video_mode_hdr, video_mode_hdr_request = -1;
int af_mode, metering_mode, drive_mode, battery_level_bars=3, efic_temp=-8, avail_shot=1024;
int gui_state, lv_movie_select, shooting_mode, shooting_type, pic_quality, shutter_count;
int shutter_count_plus_lv_actuations;
u32 raw_info[512], lens_info[128];
extern void usbplus_lj_v1(unsigned, const void *, unsigned, unsigned);
static int dma_fault;
int hpcopy_reserve(int *channel) { *channel = 3; return 0; }
int hpcopy_release(int channel) { CHECK(channel == 3); return 0; }
int xdmac_copy_sync(int channel, void *dst, void *src, unsigned n)
{
    CHECK(channel == 3 && n <= CAP);
    if (dma_fault) return -1;
    memcpy(dst, src, n);
    return 0;
}
/* Check the module registry as well as the runtime value. A missing
 * MODULE_CONFIG works until a reboot silently loses the preference. */
struct config_ref {const char *key; int *value; int initial;};
extern struct config_item {const char *name; struct config_ref *ref;} __module_config_rawusb[];
void _start(void)
{
    struct config_item *cfg = __module_config_rawusb;
    while (cfg->name && strcmp(cfg->name, "usb_chooser")) cfg++;
    CHECK(cfg->name && !strcmp(cfg->ref->key, "usb.chooser"));
    CHECK(cfg->ref->initial == 1 && *cfg->ref->value == 1);
    cfg = __module_config_rawusb;
    while (cfg->name && strcmp(cfg->name, "usb_default")) cfg++;
    CHECK(cfg->name && !strcmp(cfg->ref->key, "usb.default") && !*cfg->ref->value);
    files_ready = 1;
    int entered = fio_begin_mutation();
    CHECK(entered && !fio_usb_guard(1));
    fio_end_mutation(&entered);
    FIO_WriteFile(FIO_CreateFile("ML/LOGS/RAWTRACE.CSV"),"test\n",5);
    /* Minimal boot sector for read-only transport tests. */
    struct file *img = FIO_CreateFile("B:/MLDISK.IMG");
    img->size = 1 << 20;
    img->bytes[12] = img->bytes[16] = 2;
    img->bytes[13] = 1;
    img->bytes[20] = 8;
    img->bytes[510] = 0x55;
    img->bytes[511] = 0xaa;
    memcpy(img->bytes+54, "FAT12   ", 8);
    u32 hdr[4];
    while (io(0,hdr,sizeof(hdr))) {
        /* Fixture-only event outside both PTP opcodes. Simulate enabling
         * the temporary write toggle on the body between sessions. */
        if (!hdr[0] && !hdr[1] && !hdr[2] && !hdr[3]) {
            CHECK(!usb_writes);
            usb_writes = 1;
            continue;
        }
        if (hdr[0] == 5) {
            fault=hdr[1];
            lv=fault!=99;
            lv_movie_select=lv ? 2 : 0;
            lv_paused=fault==19;
            __recording=fault==20;
            __recording_custom=fault==21;
            fixture_restart_setup(fault);
            continue;
        }
        if (hdr[0] == 4) { fail_task=1; continue; }
        if (hdr[0] == 7) { /* another module hands over checked bytes */
            CHECK(hdr[3] <= CAP && io(0, upload, hdr[3]));
            CHECK(rawusb_apply(upload, hdr[3], hdr[2]) == (int)hdr[1]);
            continue;
        }
        if (hdr[0] == 3) { /* cable prompt and physical key fixture */
            if (!hdr[1] || hdr[1]==98) {
                popup=(struct usb_selector){0};
                usb_painted=1;
                CHECK(usb_step(USB_PTP,1)==USB_FILES);
                struct usb_selector quiet={0};
                CHECK(usb_auto_poll(&quiet, 0, USB_FILES, 0) && !quiet.visible);
                CHECK(!usb_select_poll(&popup, 1, 0, USB_FILES, 0));
                if (hdr[1]==98) continue;
                CHECK(usb_select_poll(&popup, 1, 0, USB_FILES, 800) == 1);
            } else if (hdr[1]==99) {
                unsigned event[4]={0,hdr[2],0,4};
                CHECK(!usb_raw_key((unsigned)event));
            } else CHECK(!usb_key(hdr[1]));
            continue;
        }
        if (hdr[0] == 2) {
            CHECK(hdr[3] <= CAP);
            if (hdr[3]) CHECK(io(0, upload, hdr[3]));
            __recording_custom = hdr[1] != 4;
            CHECK(fixture_writer(hdr[1], upload, hdr[3]));
            memset(upload, 0xcc, hdr[3]);
            continue;
        }
        if (hdr[0] == 1) { /* synthetic recorder event, outside USB */
            CHECK(hdr[3] <= CAP);
            if (hdr[3]) CHECK(io(0, upload, hdr[3]));
            dma_fault = !!(hdr[1] & 0x100);
            __recording_custom = hdr[1] && (hdr[1] & 255) < 4;
            usbplus_lj_v1(hdr[1] & 255, upload, hdr[3], hdr[2]);
            memset(upload, 0xcc, hdr[3]);
            continue;
        }
        CHECK(hdr[0] == 0xa1e9 || hdr[0] == 0xa1ea);
        uploaded = hdr[3];
        CHECK(uploaded <= CAP);
        if (uploaded) CHECK(io(0,upload,uploaded));
        received = sent = expected = reply.id = 0;
        int rc = (hdr[0] == 0xa1e9 ? rawusb_status : usbstor_handle)
            (NULL,ctx,hdr[0],1,hdr[1],hdr[2],0,0,0,0);
        CHECK(!rc && reply.id && reply.tid == hdr[1] && received == uploaded && sent == expected);
        io(1,&reply,sizeof(reply));
        io(1,&sent,4);
        if (sent) io(1,download,sent);
    }
    CHECK(!used);
    CHECK(!fio_usb_locked);
    finish(0);
}
