/* Canon's own movies (ALL-I, IPB, MJPG) over USB while they are recorded. 5D4 1.3.3, RAM only.
 * All file access goes through a driver table (ROM FEE8A70C: open, close, create, read, write) whose pointer is in the list of drivers in RAM at 20A04.
 * Here a copy of the table with own open, close and write takes its place. Only the file of Canon's movie writer (handle at +18 of the context at EEF4)
 * is passed on: the writer waits until the computer has taken its data, at most MU_WAIT_MS. All other files go straight to Canon's functions.
 * A clip goes to the computer when its program was asking for data as the clip began. Then the card gets only the last bytes and Canon's index,
 * which the program puts together with the data. If USB stops in the middle, the rest goes to the card. Otherwise the whole clip goes to the card.
 * Operation A1EE, key 4D560000, number of answers so far. Answer: OK with bytes sent, that number, kind | file << 4 | skipped bytes << 16, offset low, high. */
#ifndef MOVIE_USB_5D4_H
#define MOVIE_USB_5D4_H
#ifndef MU_SIM
#include "ptp.h"
#include "ptp_5d4.h"
#define MU_RAM(a) (*(volatile uint32_t *)MU_HIDE(a))
static inline uintptr_t MU_HIDE(uintptr_t a) { asm("" : "+r"(a)); return a; }
#define MU_REC() (RECORDING | lv << 8 | (uint32_t)get_halfshutter_pressed() << 16)
#define MU_SYNC() asm volatile("dsb" ::: "memory")
#define MU_ROM(i) MU_RAM(MU_ROM_TABLE + 4 * (i))
#define MU_POS(fh) ((uint64_t (*)(int, int64_t, int))0xFE4D26DB)(fh, 0, 1)
#endif
enum { MU_OP = 0xa1ee, MU_KEY = 0x4d560000, MU_WAIT_MS = 3000, MU_PART = 12 << 20, MU_ROM_TABLE = 0xFEE8A70C, MU_DRIVERS = 0x20A04 };
enum { MU_NONE, MU_DATA, MU_NAME, MU_CLOSED };
enum { MU_CMD_NEXT, MU_CMD_LOG, MU_CMD_START, MU_CMD_STOP, MU_CMD_HELLO };
#ifndef MU_LOG
#define MU_LOG 64
#endif
/* flags instead of semaphores: Canon has few of those, and four loads of a probe with two each left none for starting a clip (assert, 2026-12-27) */
struct mu_flag { volatile int up; };
static struct mu_flag mu_ask, mu_done;
static int mu_take(struct mu_flag *f, int ms) { for (int t = get_ms_clock();;) { int i = cli(), up = f->up; f->up = 0; sei(i); if (up) return 0; if (get_ms_clock() - t >= ms) return 1; msleep(ms > 1 ? 10 : 1); } }
typedef struct { uint32_t ptr, len, flag; } mu_piece;
typedef struct { uint32_t kind, h, off, ptr, len, us; } mu_event;
typedef int (*mu_write_fn)(int, void *, int);
typedef int (*mu_close_fn)(int, int);
typedef int (*mu_open_fn)(void *, char *, int, int, int);

static uint32_t mu_table[12], mu_canon, mu_place;    /* mu_place: the driver's number, 2 in the RAM dump */
static volatile int mu_inside, mu_broken, mu_sending;
static volatile uint32_t mu_flowing, mu_kind, mu_polled, mu_file, mu_answers;
static uint32_t mu_count, mu_piece_no, mu_piece_at;
static const mu_piece *mu_list;
static mu_piece mu_single;
static uint64_t mu_off;
static struct { char name[40]; uint32_t file; int created; uint64_t end; } mu_open_files[16];   /* end: what is only on the computer counts too */
static volatile int mu_no_card = 1;   /* 0: the card gets everything too */
static volatile int mu_clip;          /* the present clip goes to the computer */
static mu_event mu_log[MU_LOG];
static volatile uint32_t mu_logged;
static uint32_t mu_timeouts, mu_bytes;


static uint32_t mu_add(volatile uint32_t *p) { int i = cli(); uint32_t v = (*p)++; sei(i); return v; }
static void mu_in(int n) { int i = cli(); mu_inside += n; sei(i); }
static void mu_note(uint32_t kind, uint32_t h, uint32_t off, uint32_t ptr, uint32_t len, uint32_t us)
{
    uint32_t n = mu_add(&mu_logged);
    if (n < MU_LOG) mu_log[n] = (mu_event){ kind, h, off, ptr, len, us };
}
/* the movie writer's file: returns Canon's handle or -1 */
static int mu_movie_handle(int h)
{
    uint32_t ctx = MU_RAM(0xEEF4);
    if (ctx < 0x1000 || ctx >= 0x40000000 || (ctx & 3) || (unsigned)h > 15 || !strstr(mu_open_files[h].name, "DCIM")) return -1;
    uint32_t fh = MU_RAM(ctx + 0x18);
    return fh < 15 && MU_RAM(0x20A24 + fh * 20) == mu_place && MU_RAM(0x20A28 + fh * 20) == (uint32_t)h ? (int)fh : -1;
}
static int mu_listening(void) { return !mu_broken && mu_polled && (int)(get_ms_clock() - mu_polled) < 2000; }
static void mu_post(uint32_t kind, const mu_piece *list, uint32_t count, uint64_t off)
{
    while (!mu_take(&mu_done, 1)) ;            /* nothing left over */
    mu_list = list; mu_count = count; mu_off = off; mu_piece_no = mu_piece_at = 0;
    mu_flowing = get_ms_clock();
    MU_SYNC(); mu_kind = kind; MU_SYNC();
    mu_ask.up = 1;
}
static int mu_taken(void)
{
    if (!mu_take(&mu_done, MU_WAIT_MS)) return 1;
    int i = cli(); mu_kind = MU_NONE; mu_broken = 1; sei(i);
    mu_timeouts++;
    for (int n = 0; mu_sending && n < 500; n++) msleep(10);   /* USB may still read the data */
    return 0;
}
static int mu_open(void *dev, char *name, int flags, int mode, int fd)
{
    mu_in(1);
    int h = ((mu_open_fn)MU_ROM(0))(dev, name, flags, mode, fd);
    if ((unsigned)h < 16) {
        snprintf(mu_open_files[h].name, sizeof(mu_open_files[h].name), "%s", name ? name : "");
        mu_open_files[h].file = 0; mu_open_files[h].end = 0; mu_open_files[h].created = flags & 0x200;
    }
    uint32_t w[4] = { 0 }; int n = name ? strlen(name) : 0;
    if (n) memcpy(w, name + (n > 16 ? n - 16 : 0), n > 16 ? 16 : n);
    mu_note(0x40, (h & 0xffff) | flags << 16, w[0], w[1], w[2], w[3]);
    mu_in(-1);
    return h;
}
static int mu_close(int h, int fd)
{
    mu_in(1);
    if ((unsigned)h < 16) {
        uint32_t file = mu_open_files[h].file;
        if (file) {
            mu_note(MU_CLOSED, h, file, 0, 0, 0);
            if (mu_clip && mu_listening()) { mu_file = file; mu_post(MU_CLOSED, &mu_single, 0, 0); mu_taken(); }
        }
        mu_open_files[h].file = 0; mu_open_files[h].name[0] = 0;
    }
    int r = ((mu_close_fn)MU_ROM(1))(h, fd);
    mu_in(-1);
    return r;
}
static uint32_t mu_files;
static int mu_write(int h, void *ptr, int len)
{
    mu_in(1);
    int fh = len > 0 ? mu_movie_handle(h) : -1, sent = 0, skip = 0, pieces = 0, direct = 0;
    uint64_t off = 0;
    if (fh >= 0) {
        off = mu_open_files[h].end ? mu_open_files[h].end : MU_POS(fh);
        int fresh = !mu_open_files[h].file;
        if (fresh) mu_open_files[h].file = ++mu_files;
        if (fresh && !off && mu_open_files[h].created && strstr(mu_open_files[h].name, ".DAT")) mu_clip = mu_listening();    /* a new clip */
        if (mu_clip && mu_listening()) {
            mu_file = mu_open_files[h].file;
            if (fresh) {
                mu_single = (mu_piece){ (uint32_t)(uintptr_t)mu_open_files[h].name, sizeof(mu_open_files[h].name), 0 };
                mu_post(MU_NAME, &mu_single, 1, 0); mu_taken();
            }
            uint32_t ctx = MU_RAM(0xEEF4), n = MU_RAM(ctx + 0x90);
            mu_single = (mu_piece){ (uint32_t)(uintptr_t)ptr, len, 0 };
            int scatter = (uint32_t)(uintptr_t)ptr == MU_RAM(ctx + 0x94) && (uint32_t)len == MU_RAM(ctx + 0x98) && n && n < 4096;
            if (!mu_broken) {
                if (scatter) mu_post(MU_DATA, (const mu_piece *)(uintptr_t)MU_RAM(ctx + 0x8C), n, off);
                else mu_post(MU_DATA, &mu_single, 1, off);
                sent = 1;
                pieces = scatter ? n : 0;
                /* SD: only the video and sound go through the list. CF: the writer has no list (mode +88 is not 2, FE386C46), all it writes to a new file is video and sound */
                skip = mu_no_card && (scatter || (MU_RAM(ctx + 0x88) != 2 && mu_open_files[h].created && strstr(mu_open_files[h].name, ".DAT")));
                direct = skip && !scatter;
            }
        }
    }
    uint32_t t = get_ms_clock();
    int r = skip ? len : ((mu_write_fn)MU_ROM(4))(h, ptr, len);
    int start = direct && !off ? len < 4096 ? len : 4096 : 0;           /* Canon joins this file with the index at the end: never leave it empty */
    if (start && ((mu_write_fn)MU_ROM(4))(h, ptr, start) != start) r = -1;
    if (skip || (fh >= 0 && mu_open_files[h].end)) mu_open_files[h].end = off + len;
    if (fh >= 0) {
        t = get_ms_clock() - t;
        uint32_t w = get_ms_clock();
        if (sent && !mu_taken() && skip && r == len) r = start + ((mu_write_fn)MU_ROM(4))(h, (char *)ptr + start, len - start);   /* from here on to the card */
        mu_note(MU_DATA | pieces << 16 | (r != len) << 7 | mu_open_files[h].file << 8, h, (uint32_t)off, (uint32_t)(uintptr_t)ptr, len, t | (get_ms_clock() - w) << 16);
        mu_bytes += len;
    }
    mu_in(-1);
    return r;
}
static int mu_handler(void *priv, struct ptp_context *c, uint32_t op, uint32_t session, uint32_t trans, uint32_t key, uint32_t k, uint32_t cmd, uint32_t p4, uint32_t p5)
{
    if (!c || !c->send_resp) return 1;
    struct ptp_msg r = { .id = PTP_RC_GeneralError, .session = session, .transaction = trans };
    if (!session || !c->send_data || key != MU_KEY) return c->send_resp(c->handle, &r);
    r.param_count = 5; r.param[1] = k;
    if (cmd == MU_CMD_LOG) {
        uint32_t n = mu_logged < MU_LOG ? mu_logged : MU_LOG, size = n * sizeof(mu_event);
        if (n && c->send_data(c->handle, mu_log, size, size, 0, 0, 0)) r.param_count = 0;
        else { r.id = PTP_RC_OK; r.param[0] = size; r.param[2] = mu_logged; r.param[3] = mu_timeouts | mu_broken << 16 | mu_inside << 17; r.param[4] = mu_bytes; }
        return c->send_resp(c->handle, &r);
    }
    if (cmd == MU_CMD_START || cmd == MU_CMD_STOP) {
#if defined(MU_START) || defined(MU_CORE)
        if (cmd == MU_CMD_START) mu_no_card = p4;
        if (!RECORDING == (cmd == MU_CMD_START)) fake_simple_button(0x1E);       /* REC; schedule_movie_start() did nothing here */
        r.param[2] = RECORDING;
        r.id = PTP_RC_OK;
#endif
        return c->send_resp(c->handle, &r);
    }
    if (cmd == MU_CMD_HELLO) {                      /* the program starts to count at 0; not in the middle of a clip */
        int i = cli(), busy = mu_inside || mu_kind || mu_sending;
        for (int h = 0; h < 16; h++) busy |= mu_open_files[h].file;
        if (!busy) { mu_answers = 0; mu_broken = 0; mu_no_card = 1; r.id = PTP_RC_OK; }
        sei(i);
        r.param[2] = mu_files; r.param[3] = MU_REC();
        return c->send_resp(c->handle, &r);
    }
    if (k != mu_answers) { r.param_count = 0; return c->send_resp(c->handle, &r); }
    mu_polled = get_ms_clock() | 1;
    r.id = PTP_RC_OK;
    int i = cli(); if (mu_kind) mu_sending = 1; sei(i);
    if (!mu_sending) {
        /* Canon needs its USB task when a movie starts (assert on 2026-12-27 with a wait of 200 ms in every answer): only wait once the clip's data flows */
        if ((int)(get_ms_clock() - mu_flowing) < 1000) mu_take(&mu_ask, 20);
        i = cli(); if (mu_kind) mu_sending = 1; sei(i);
    }
    mu_polled = get_ms_clock() | 1;
    r.param[3] = MU_REC(); r.param[4] = mu_broken | mu_clip << 1;        /* without data: broken means say hello again */
    if (mu_sending) {
        uint32_t kind = mu_kind, size = 0, skip = 0, last = 1;
        if (mu_piece_no < mu_count) {
            const mu_piece *p = mu_list + mu_piece_no;
            uint32_t a = p->ptr + mu_piece_at, left = p->len - mu_piece_at;
            skip = a & 4095; size = left > MU_PART ? MU_PART : left;      /* from a 4096 byte border, like all that was ever sent */
            r.param[3] = (uint32_t)mu_off; r.param[4] = (uint32_t)(mu_off >> 32);
            if (c->send_data(c->handle, (void *)(uintptr_t)(a - skip), size + skip, size + skip, 0, 0, 0)) {
                mu_broken = 1; mu_kind = MU_NONE; r.id = PTP_RC_GeneralError; r.param_count = 0; size = 0;
            } else {
                mu_off += size; mu_piece_at += size;
                if (mu_piece_at >= p->len) { mu_piece_no++; mu_piece_at = 0; }
                last = mu_piece_no >= mu_count;
            }
        }
        r.param[0] = size ? size + skip : 0; r.param[2] = kind | (mu_file & 0xfff) << 4 | skip << 16;
        if (r.id == PTP_RC_OK) mu_answers++;
        if (last) { mu_kind = MU_NONE; MU_SYNC(); }
        mu_sending = 0; MU_SYNC();
        if (last) mu_done.up = 1;
    }
    return c->send_resp(c->handle, &r);
}
/* 0 when the operation is there; Canon forgets it with a new connection */
static int mu_register(void)
{
    canon_ptp_handler h = 0;
    int e = ptp_5d4_find_operation(MU_OP, &h);
    return e == 25 ? ptp_5d4_add_operation(MU_OP, mu_handler, 0) : e || h != mu_handler;
}
static int mu_on(void)
{
    if (mu_canon) return 0;
    for (mu_place = 0; MU_RAM(MU_DRIVERS + 4 * mu_place) != MU_ROM_TABLE; mu_place++)
        if (mu_place == 7) return 1;
    for (int i = 0; i < 12; i++) mu_table[i] = MU_ROM(i);
    if (mu_table[0] != 0xFE0B22CB || mu_table[1] != 0xFE0B21BB || mu_table[4] != 0xFE0B244D) return 2;
    if (mu_register()) return 4;
    mu_table[0] = (uint32_t)(uintptr_t)mu_open; mu_table[1] = (uint32_t)(uintptr_t)mu_close; mu_table[4] = (uint32_t)(uintptr_t)mu_write;
    MU_SYNC();
    mu_canon = MU_ROM_TABLE;
    MU_RAM(MU_DRIVERS + 4 * mu_place) = (uint32_t)(uintptr_t)mu_table;
    return 0;
}
static int mu_off_now(void)
{
    canon_ptp_handler h = 0;
    if (!mu_canon) return 0;
    if (MU_RAM(MU_DRIVERS + 4 * mu_place) != (uint32_t)(uintptr_t)mu_table) return 1;
    MU_RAM(MU_DRIVERS + 4 * mu_place) = MU_ROM_TABLE; MU_SYNC();
    mu_broken = 1; mu_clip = 0;
    for (int i = 0; i < 600 && mu_inside; i++) msleep(10);
    if (mu_inside) return 2;
    if (!ptp_5d4_find_operation(MU_OP, &h) && h == mu_handler && ptp_5d4_remove_operation(MU_OP, 0)) return 3;
    mu_canon = 0;
    return 0;
}
#ifdef MU_CORE
/* Destination USB of Movie rec quality (movie_card 3) puts it in place, any other choice takes it out, never during a clip. */
static void movie_usb_task(void * unused)
{
    while (1)
    {
        msleep(500);
        if (RECORDING || mu_inside)
            continue;
        if (movie_card == 3 && !mu_canon)
            mu_on();
        else if (movie_card == 3)
            mu_register();
        else if (mu_canon)
            mu_off_now();
    }
}
TASK_CREATE("movie_usb", movie_usb_task, 0, 0x1c, 0x1000);
#endif
#endif
