/* hfrlog: crop_log v7 RAM logger, armed to log once in standby and twice
 * while Canon records (written for HFR 100/119.88p). 5D4 1.3.3.
 * No MMIO reads (the opt-in TG MMIO pass of crop_log is removed).
 *
 * Purpose: confirm the per-mode readout configuration decoded from firmware 1.3.3.
 *
 * READ-ONLY. This module performs no MMIO writes, no engio/CMOS/IFE writes,
 * no property changes and no writes to Canon memory. It only reads:
 *   - Canon RAM state blocks (LvHeadControl 0x12F38/0x12F88, 0x21A54,
 *     PROP_VIDEO_MODE copy at 0x364B4);
 *   - LvPath current scan mode/FIFO size (0x1362C);
 *   - Canon's engio shadow via shamem_read (FE48CD38) for a few TG words.
 *     Canon's _engio_write (FE4E6588) keeps no shadow, so these read 0 on
 *     1.3.3; they are logged only to document that;
 *   - OPT-IN ONLY ("TG MMIO reads", default OFF): direct reads of a short
 *     list of D0006xxx/D0007xxx registers. No hardware evidence yet that
 *     reading this block is side-effect free; a bad read could hang;
 *   - EDMAC address/geometry: shadow words, plus the live pointer of the
 *     four channels rawusb already reads directly on hardware;
 *   - bounded property tables via the pointers at 0x12F38 +0x0C/+0x28/
 *     +0x2C/+0x30, only after validating the whole range lies in RAM.
 * The only write is the log file ML/LOGS/CRnnn.LOG (never overwritten).
 */
#include <dryos.h>
#include <module.h>
#include <menu.h>
#include <property.h>
#include <propvalues.h>
#include <fio-ml.h>
#include <lens.h>
#include <string.h>

extern uint32_t shamem_read(uint32_t addr);

#define LOG_VERSION 7
static int phase;   /* 0 standby, 1 rec +2 s, 2 rec +6 s */

/* RAM: cached 0x00000000-0x3FFFFFFF, uncached alias 0x40000000-0x7FFFFFFF.
 * Earlier hardware probes read 0x761A8000 and 0x6D17F000 successfully. The
 * first 16 KiB (vectors) are excluded. */
static int ram_range_ok(uint32_t addr, uint32_t len)
{
    if (addr & 3) return 0;
    if (len == 0 || len > 0x10000) return 0;
    uint32_t phys = addr & 0x3FFFFFFF;
    if (addr >= 0x80000000) return 0;
    if (phys < 0x4000) return 0;
    if (phys + len > 0x40000000 || phys + len < phys) return 0;
    return 1;
}

static FILE *file;
static int io_error;
static char line[160];
static char wbuf[8192];   /* batch small lines into fewer card writes */
static int wlen;

static void flush_out(void)
{
    if (file && !io_error && wlen > 0 && FIO_WriteFile(file, wbuf, wlen) != wlen)
        io_error = 1;
    wlen = 0;
}

static void close_out(void)
{
    flush_out();
    if (file) FIO_CloseFile(file);
    file = 0;
}

static void out(const char *fmt, ...)
{
    if (!file || io_error) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof(line)) n = sizeof(line) - 1;
    if (wlen + n > (int)sizeof(wbuf)) flush_out();
    memcpy(wbuf + wlen, line, n);
    wlen += n;
}

/* Dump a validated RAM block, 8 words per line. */
static void dump_block(const char *name, uint32_t addr, uint32_t len)
{
    if (!ram_range_ok(addr, len))
    {
        out("BLK %s %08X %X INVALID\n", name, addr, len);
        return;
    }
    out("BLK %s %08X %X\n", name, addr, len);
    for (uint32_t off = 0; off < len && !io_error; off += 32)
    {
        uint32_t w[8];
        for (int i = 0; i < 8; i++)
            w[i] = (off + 4 * i < len) ? *(volatile uint32_t *)(addr + off + 4 * i) : 0;
        out("%08X: %08X %08X %08X %08X %08X %08X %08X %08X\n", addr + off,
            w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
    }
    out("END %s\n", name);
}

/* Engio shadow range [start, end] inclusive, word steps. */
static void dump_shadow(uint32_t start, uint32_t end)
{
    out("SHD %08X %08X\n", start, end);
    for (uint32_t a = start; a <= end && !io_error; a += 32)
    {
        uint32_t w[8];
        for (int i = 0; i < 8; i++)
            w[i] = (a + 4 * i <= end) ? shamem_read(a + 4 * i) : 0;
        out("%08X: %08X %08X %08X %08X %08X %08X %08X %08X\n", a,
            w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
    }
}

/* Property table pointer at state+off: log 16 header bytes before the data
 * pointer (record ID/size if present) and a bounded dump. */
static void dump_prop(const char *name, uint32_t slot, uint32_t len)
{
    uint32_t p = *(volatile uint32_t *)slot;
    out("PTR %s slot=%08X value=%08X\n", name, slot, p);
    if (ram_range_ok(p - 16, 16))
        dump_block("hdr", p - 16, 16);
    dump_block(name, p, len);
}

static void dump_edmac(void)
{
    /* base, live-read allowed (already read directly by rawusb on camera) */
    static const struct { uint32_t base; int live; const char *name; } ch[] = {
        {0xD0004200, 0, "mem1_wr2"},
        {0xD0026400, 0, "edmac8"},
        {0xD0058000, 0, "edmac22"},
        {0xD0058C00, 0, "edmac41"},
        {0xD0004100, 0, "routed0"},
        {0xD0030300, 0, "routed1"},
    };
    for (unsigned int i = 0; i < COUNT(ch); i++)
    {
        uint32_t live = ch[i].live ? *(volatile uint32_t *)(ch[i].base + 8) : 0;
        uint32_t geo = shamem_read(ch[i].base + 0x10);
        out("EDM %s base=%08X addr=%08X geo=%08X rows=%d bytes=%d xa=%08X live=%08X\n",
            ch[i].name, ch[i].base, shamem_read(ch[i].base + 8), geo,
            (geo >> 16) + 1, geo & 0xFFFF, shamem_read(ch[i].base + 0x14), live);
    }
}


static int last_number = -1;
static int last_ok;

static int open_log(char *name, int size)
{
    FIO_CreateDirectory("ML/LOGS");
    for (int n = 0; n < 1000; n++)
    {
        uint32_t existing;
        snprintf(name, size, "ML/LOGS/HF%03d.LOG", n);
        if (FIO_GetFileSize(name, &existing) == 0) continue;   /* exists */
        file = FIO_CreateFile(name);
        if (!file) return -1;
        return n;
    }
    return -1;
}

extern volatile int lv_5d4;
extern int gui_menu_shown(void);

/* LvPath current ScanMode (0x1362C); valid LV scan modes from ROM FEE30588. */
static int scanmode_valid(uint32_t sm)
{
    return sm == 1 || sm == 5 || sm == 6 || sm == 11 || sm == 13;
}

static void do_log(void)
{
    /* Called only after the ML menu has closed (see poll). On 5D4 the LV
     * property flag can read off while ML's menu is (or was just) shown,
     * so LV is judged from PROP_LV_ACTION (lv_5d4/lv) OR Canon's own
     * LvPath scan-mode word. If neither says LV, log anyway with lvwarn=1:
     * all reads are range-checked RAM reads, so this is safe. */
    uint32_t sm = *(volatile uint32_t *)0x1362C;
    int lv_flag = lv_5d4 || lv;
    int lvwarn = !(lv_flag || scanmode_valid(sm));

    char name[32];
    io_error = 0;
    wlen = 0;
    int n = open_log(name, sizeof(name));
    if (n < 0)
    {
        NotifyBox(3000, "hfrlog: cannot create log");
        last_ok = 0;
        return;
    }

    uint32_t t0 = get_ms_clock();
    out("CROPLOG %d 5D4.133 HFRLOG 1 phase=%d\n", LOG_VERSION, phase);
    out("LVCHECK lv=%d lv_5d4=%d scanmode=%08X lvwarn=%d\n", lv, lv_5d4, sm, lvwarn);
    out("TAG movie=%d res=%d fps=%d crop=%d dispsize=%d movie_select=%d "
        "shoot_mode=%d raw_iso=%d rec=%d ms=%d\n",
        is_movie_mode(), video_mode_resolution, video_mode_fps, video_mode_crop,
        lv_dispsize, lv_movie_select, shooting_mode, lens_info.raw_iso,
        RECORDING_STATE, t0);
    out("KEY headmode_candidate=%08X vsize=%08X d6014_copy=%08X\n",
        *(volatile uint32_t *)(0x12F88 + 0x20), *(volatile uint32_t *)(0x12F38 + 0x3C),
        *(volatile uint32_t *)(0x12F88 + 0x70));

    /* Canon RAM state. */
    dump_block("lvhead", 0x12F00, 0x600);      /* 0x12F38, 0x12F88, 0x130E4 tables */
    dump_block("hmdglob", 0x21A54, 0x80);
    dump_block("videomode", 0x364B4, 0x40);

    dump_block("lvpath", 0x13600, 0x100);    /* [0x1362C] ScanMode, +0x2C/+0x30 FIFO */

    /* v5: RAW/YUV path parameter blocks (RAM only). BayerRawPath state at
     * 0x13600 (param block ptr at +0x10), DirectSSCapture (YUV/Pepper) state
     * at 0x135C8 (+0x10), per-frame descriptors published at 0x18C30 (Bayer)
     * and 0x18C4C (YUV). Looking for 4248/2214/4104/2166 size fields. */
    dump_block("pathstates", 0x13580, 0x80);
    dump_block("descslots", 0x18C00, 0x80);
    /* v6: path-framework table in RAM (0x842C held a pointer to the
     * DirectSSCapture vtable FEDE372C in the 1080p RAM snapshot) */
    dump_block("pathtab", 0x8000, 0x800);

    /* v7: Canon's engine-register shadow (same buffer as shamem_read:
     * [0x9FE8] = 0x40D6C000 in RAM4). The Pepper/Xreson drivers write every
     * register to MMIO and to shadow+(addr&0xFFFFF), so configured sizes are
     * readable here although the MMIO registers read back 0. RAM reads only. */
    {
        uint32_t sh = *(volatile uint32_t *)0x9FE8;
        static const uint32_t pages[] = {
            0x08000, 0x11000, 0x15000, 0x16000, 0x26000, 0x30000, 0x37000,
            0x42000, 0x45000, 0x4C000, 0x53000, 0x58000, 0x6D000, 0x71000,
        };
        out("SHADOW base=%08X\n", sh);
        for (unsigned int i = 0; i < COUNT(pages); i++)
        {
            char nm[16];
            snprintf(nm, sizeof(nm), "sh%05X", pages[i]);
            dump_block(nm, sh + pages[i], 0x1000);
        }
    }
    {
        static const struct { const char *n; uint32_t slot; uint32_t len; } pp[] = {
            {"bayerparam", 0x13600 + 0x10, 0x400},
            {"yuvparam",   0x135C8 + 0x10, 0x400},
            {"bayerdesc",  0x18C30,        0x400},
            {"yuvdesc",    0x18C4C,        0x400},
        };
        for (unsigned int i = 0; i < COUNT(pp); i++)
            dump_prop(pp[i].n, pp[i].slot, pp[i].len);
    }

    /* Engio shadow: expected all zero on 1.3.3 (no shadow kept for TG). */
    dump_shadow(0xD0006000, 0xD000601C);
    dump_shadow(0xD0006800, 0xD000680C);

    dump_edmac();

    /* Property tables referenced by LvHeadControl (bounded, validated). */
    dump_prop("mode30039", 0x12F38 + 0x0C, 0x800);
    dump_prop("p28", 0x12F38 + 0x28, 0x400);
    dump_prop("cmos10022", 0x12F38 + 0x2C, 0x8000);
    dump_prop("ife1001f", 0x12F38 + 0x30, 0x1000);
    /* hfrlog: clock-generator command lists (RAM 0x76A4, ROM FEF39F40)
     * and the Sio0 driver state (0x32594) - plain RAM reads. */
    dump_block("pllcmd", 0x76A0, 0x100);
    dump_block("sio0", 0x32500, 0x200);
    dump_block("lipsync", 0x13760, 0x80);

    /* Re-read key RAM words to show stability during the dump. */
    out("KEY2 scanmode=%08X vsize=%08X\n", *(volatile uint32_t *)0x1362C,
        *(volatile uint32_t *)(0x12F38 + 0x3C));

    out("DONE ms=%d io_error=%d\n", get_ms_clock() - t0, io_error);

    close_out();
    last_number = n;
    last_ok = !io_error;

    NotifyBox(3000, "hfrlog: %s %s%s", name, io_error ? "WRITE ERROR" : "saved",
              lvwarn ? " (LV not detected)" : "");
}



/* Arm state machine (shoot task, about every 50 ms):
 *  armed=1: wait for menu closed + 2 s, log phase 0 (standby) if not
 *           recording, then wait for recording;
 *  armed=2: recording seen -> log phase 1 at +2 s, phase 2 at +6 s, done.
 *  Gives up after 10 min armed without a recording. */
static int armed, t_mark, t_arm;
static char status[40] = "";

static unsigned int poll(unsigned int ctx)
{
    (void)ctx;
    if (!armed) return CBR_RET_CONTINUE;
    int now = get_ms_clock();
    /* While armed, the menu restarts the 2 s standby delay. Once recording
     * (armed == 2), t_mark is the recording start: keep it. */
    if (gui_menu_shown()) { if (armed == 1) t_mark = 0; return CBR_RET_CONTINUE; }
    if (armed == 1)
    {
        if (now - t_arm > 600000) { armed = 0; snprintf(status, sizeof(status), "timeout"); NotifyBox(3000, "hfrlog: no recording, disarmed"); return CBR_RET_CONTINUE; }
        if (!t_mark) t_mark = now;
        if (phase == 0 && !RECORDING && now - t_mark >= 2000)
        {
            do_log(); phase = 1;
            snprintf(status, sizeof(status), "standby HF%03d, start rec", last_number);
            NotifyBox(4000, "hfrlog: standby saved. Now start recording.");
        }
        if (RECORDING && phase == 0) phase = 1;   /* recording already running: no standby log */
        if (RECORDING && phase >= 1) { armed = 2; t_mark = now; }
        return CBR_RET_CONTINUE;
    }
    if (!RECORDING) { armed = 0; snprintf(status, sizeof(status), "rec stopped early"); return CBR_RET_CONTINUE; }
    if (phase == 1 && now - t_mark >= 2000) { do_log(); phase = 2; }
    else if (phase == 2 && now - t_mark >= 6000)
    {
        do_log(); phase = 3; armed = 0;
        snprintf(status, sizeof(status), "done, last HF%03d", last_number);
        NotifyBox(5000, "hfrlog: done. Stop recording.");
    }
    return CBR_RET_CONTINUE;
}

static MENU_SELECT_FUNC(arm_select)
{
    if (RECORDING) { NotifyBox(3000, "hfrlog: stop recording, then arm"); return; }
    armed = 1; phase = 0; t_mark = 0; t_arm = get_ms_clock();
    snprintf(status, sizeof(status), "armed: close menu");
    NotifyBox(4000, "hfrlog: close the menu; standby log in 2 s");
}

static MENU_UPDATE_FUNC(arm_update)
{
    if (status[0]) MENU_SET_RINFO("%s", status);
}

static struct menu_entry menu[] = {
    {
        .name = "HFR log (arm)",
        .select = arm_select,
        .update = arm_update,
        .help = "Read-only RAM logs: 1 in standby, 2 while recording (+2 s, +6 s).",
        .help2 = "Arm in 100p standby, close menu, wait, then press record.",
    },
};

static unsigned int init(void)
{
    if (!is_camera("5D4", "1.3.3")) return 1;
    menu_add("Debug", menu, COUNT(menu));
    return 0;
}

static unsigned int deinit(void)
{
    menu_remove("Debug", menu, COUNT(menu));
    return 0;
}

MODULE_INFO_START()
    MODULE_INIT(init)
    MODULE_DEINIT(deinit)
MODULE_INFO_END()
MODULE_CBRS_START()
    MODULE_CBR(CBR_SHOOT_TASK, poll, 0)
MODULE_CBRS_END()
