/** \file
 * Common startup code (for all models).
 *
 * !!!!!! FOR NEW PORTS, READ PROPERTY.C FIRST !!!!!!
 * OTHERWISE YOU CAN CAUSE PERMANENT CAMERA DAMAGE
 * 
 */
/*
 * Copyright (C) 2009 Trammell Hudson <hudson+ml@osresearch.net>
 * 
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the
 * Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#include "dryos.h"
#ifdef CONFIG_5D4
#include "usb_hold.h"
#include "timer.h"
#endif
#include "dryos_rpc.h"
#include "config.h"
#include "version.h"
#include "bmp.h"
#include "menu.h"
#include "property.h"
#include "consts.h"
#include "tskmon.h"
#include "rom_values.h"

#include "boot-hack.h"
#include "ml-cbr.h"
#include "backtrace.h"

extern int uart_printf(const char * fmt, ...);

extern void platform_post_init();

#if defined(FEATURE_GPS_TWEAKS)
#include "gps.h"
#endif

#if defined(CONFIG_HELLO_WORLD)
#include "fw-signature.h"
#endif

#if defined(CONFIG_MMU_REMAP)
#include "patch.h"
#endif

static int _hold_your_horses = 1; // 0 after config is read
int ml_started = 0; // 1 after ML is fully loaded
int ml_gui_initialized = 0; // 1 after gui_main_task is started 
struct task *first_task = 0; // first item in the array of task structs

/* Off: the QEMU port has its capture. Define to write ML/LOGS/MPUBOOT.BIN 5 s after start. */
//~ #define CONFIG_5D4_MPU_BOOT_LOG

#ifdef CONFIG_5D4_MPU_BOOT_LOG
/* Capture the first MPU exchange for the 5D4 QEMU port. The Canon rings are
 * initialized after this hook is installed, so ignore empty slots. */
extern void (*volatile pre_isr_hook)(uint32_t);
extern void (*volatile post_isr_hook)(uint32_t);
extern const char *const mpu_send_ring_buffer[50];
extern const char *const mpu_recv_ring_buffer[80];
extern volatile uint32_t mpu_send_ring_buffer_tail;
extern volatile uint32_t mpu_recv_ring_buffer_tail;
static struct {
    uint8_t direction;
    uint8_t length;
    uint8_t bytes[96];
} mpu_boot_records[512];
static volatile uint32_t mpu_boot_count;
static uint32_t mpu_send_seen, mpu_recv_seen;

static void mpu_boot_collect(const char *const *ring, uint32_t size,
                             volatile uint32_t *tail, uint32_t *seen, uint8_t direction)
{
    uint32_t end = *tail;
    if (end >= size) return;
    while (*seen != end && mpu_boot_count < COUNT(mpu_boot_records))
    {
        const char *slot = ring[*seen];
        if ((uintptr_t)slot >= 0x1000 && (uintptr_t)slot < 0x80000000)
        {
            const uint8_t *message = (const uint8_t *)slot + 4;
            uint32_t len = message[0];
            if (len >= 4 && len <= sizeof(mpu_boot_records[0].bytes))
            {
                uint32_t n = mpu_boot_count;
                mpu_boot_records[n].direction = direction;
                mpu_boot_records[n].length = len;
                for (uint32_t i = 0; i < len; i++)
                    mpu_boot_records[n].bytes[i] = message[i];
                mpu_boot_count = n + 1;
            }
        }
        *seen = (*seen + 1) % size;
    }
}

static void mpu_boot_pre_isr(uint32_t irq)
{
    if (irq == 0x2a || irq == 0x12a || irq == 0x147 || irq == 0x1b)
        mpu_boot_collect(mpu_send_ring_buffer, 50, &mpu_send_ring_buffer_tail,
                         &mpu_send_seen, 0);
}

static void mpu_boot_post_isr(uint32_t irq)
{
    if (irq == 0x147)
        mpu_boot_collect(mpu_recv_ring_buffer, 80, &mpu_recv_ring_buffer_tail,
                         &mpu_recv_seen, 1);
}

static void mpu_boot_save_task(void *unused)
{
    msleep(5000);
    uint32_t irq = cli();
    if (pre_isr_hook == mpu_boot_pre_isr) pre_isr_hook = NULL;
    if (post_isr_hook == mpu_boot_post_isr) post_isr_hook = NULL;
    uint32_t count = mpu_boot_count;
    sei(irq);
    FILE *file = FIO_CreateFile("ML/LOGS/MPUBOOT.BIN");
    if (file)
    {
        const uint32_t header[2] = {0x3155504d, count}; /* MPU1 */
        FIO_WriteFile(file, header, sizeof(header));
        FIO_WriteFile(file, mpu_boot_records, count * sizeof(mpu_boot_records[0]));
        FIO_CloseFile(file);
    }
}
#endif

/**
 * Called by DryOS when it is dispatching (or creating?)
 * a new task.
 */
static void
my_task_dispatch_hook(
        struct context **p_context_old,    /* on new DryOS (6D+), this argument is different (small number, unknown meaning) */
        struct task *prev_task_unused,     /* only present on new DryOS */
        struct task *next_task_new         /* only present on new DryOS; old versions use HIJACK_TASK_ADDR */
)
{
    struct task * next_task = 
        #ifdef CONFIG_NEW_DRYOS_TASK_HOOKS
        next_task_new;
        #else
        *(struct task **)(HIJACK_TASK_ADDR);
        #endif

/* very verbose; disabled by default */
#undef DEBUG_TASK_HOOK
#ifdef DEBUG_TASK_HOOK
#ifdef CONFIG_NEW_DRYOS_TASK_HOOKS
    /* new DryOS */
    qprintf("[****] task_hook(%x) %x(%s) -> %x(%s), from %x\n",
        p_context_old,
        prev_task_unused, prev_task_unused ? prev_task_unused->name : "??",
        next_task, next_task ? next_task->name : "??",
        read_lr()
    );
#else
    /* old DryOS */
    qprintf("[****] task_hook(%x) -> %x(%s), from %x\n",
        p_context_old,
        next_task, next_task ? next_task->name : "??",
        read_lr()
    );
#endif  /* CONFIG_NEW_DRYOS_TASK_HOOKS */
#endif  /* DEBUG_TASK_HOOK */

    if (!next_task)
        return;

#ifdef CONFIG_NEW_DRYOS_TASK_HOOKS
    /* on new DryOS, first argument is not context; get it from the task structure */
    /* this also works for some models with old-style DryOS, but not all */
    struct context *context = next_task->context;
#else
    /* on old DryOS, context is passed as argument
     * on some models (not all!), it can be found in the task structure as well */
    struct context *context = p_context_old ? (*p_context_old) : 0;
#endif
    
    if (!context)
        return;
    
#ifdef CONFIG_TSKMON
    tskmon_task_dispatch(next_task);
#endif
    
#ifdef CONFIG_5D4
    usb_hold_install();
#endif

    if (ml_started)
    {
        /* all task overrides should be done by now */
        return;
    }

    // Do nothing unless a new task is starting via the trampoile
    if(context->pc != (uint32_t)task_trampoline)
        return;

    thunk entry = (thunk) next_task->entry;

    qprintf("[****] Starting task %x(%x) %s\n", next_task->entry, next_task->arg, next_task->name);

    // Search the task_mappings array for a matching entry point
    extern struct task_mapping _task_overrides_start[];
    extern struct task_mapping _task_overrides_end[];
    struct task_mapping *mapping = _task_overrides_start;

    for( ; mapping < _task_overrides_end ; mapping++ )
    {
#if defined(POSITION_INDEPENDENT)
        mapping->replacement = PIC_RESOLVE(mapping->replacement);
#endif
        thunk original_entry = mapping->orig;
        if( original_entry != entry )
            continue;

/* -- can't call debugmsg from this context */
        qprintf("[****] Replacing task %x with %x\n",
            original_entry,
            mapping->replacement
        );

        next_task->entry = mapping->replacement;
        break;
    }
}

/** Call all of the init functions  */
static void
call_init_funcs()
{
    extern struct task_create _init_funcs_start[];
    extern struct task_create _init_funcs_end[];
    struct task_create * init_func = _init_funcs_start;

    for( ; init_func < _init_funcs_end ; init_func++ )
    {
#if defined(POSITION_INDEPENDENT)
        init_func->entry = PIC_RESOLVE(init_func->entry);
        init_func->name = PIC_RESOLVE(init_func->name);
#endif
        DebugMsg( DM_MAGIC, 3,
            "Calling init_func %s (%x)",
            init_func->name,
            (uint32_t) init_func->entry
        );
        thunk entry = (thunk) init_func->entry;
        boot_mark("init begin", init_func->name);
        entry();
        boot_mark("init end", init_func->name);
    }
}

static void nop( void ) { }
void menu_init( void ) __attribute__((weak,alias("nop")));
void debug_init( void ) __attribute__((weak,alias("nop")));

static int magic_off = 0; // Set to 1 to disable ML
static int magic_off_request = 0;

int magic_is_off() 
{
    return magic_off; 
}

void _disable_ml_startup() {
    magic_off_request = 1;
}

#ifdef CONFIG_5D4
/* SET was released before the startup decision: the user is no longer
 * holding it, so do not skip ML (5D4 "hold SET" semantics). */
void _cancel_disable_ml_startup() {
    magic_off_request = 0;
}

/* Boot-time GUI event log.
 *
 * Records the events gui_main_task receives around ML startup, plus the
 * decisions of the "SET at startup" check, so a boot that ends with ML off
 * can be explained from the card afterwards. This has to live in the core:
 * modules are loaded after the startup decision and cannot see these events.
 *
 * ML/LOGS/BOOTSKIP.LOG is written only when the SET check turns ML off,
 * so a later normal boot does not overwrite it.
 * ML/LOGS/BOOTEVT.LOG is written on every normal boot.
 * If ML does not come up and BOOTSKIP.LOG was not updated, the SET check
 * was not the cause. */
static struct {
    int16_t kind;
    int16_t type;
    int32_t param;
    uint32_t obj;
    int32_t arg;
    uint32_t repeat;    /* further identical (kind, type, param, arg) records */
} boot_evt[128];
static volatile int boot_evt_count;
static volatile int boot_evt_dropped;

/* GUI bursts must not displace timing records. */
static struct boot_stamp {
    int ms;
    const char *stage;
    const char *name;
} stamps[192];
static int stamp_count;
static struct semaphore *menu_start;
static int fast_boot;
volatile int boot_gui_ready;
static volatile int set_window_closed;

static int fast_boot_enabled(void)
{
    return config_flag_file_setting_load("ML/SETTINGS/FASTBOOT");
}
static volatile int loader_done;

void boot_modules_done(void)
{
    boot_mark("module task finished startup", "");
    loader_done = 1;
}

/* Module callbacks can be visible before their init functions return.
 * Keep the original deadline if loading stalls or depends on ml_started. */
static void settle_startup(void)
{
    if (!fast_boot)
    {
        msleep(500);
        return;
    }

#ifdef CONFIG_MODULES
    int start = get_ms_clock();
#endif
    msleep(100);
#ifdef CONFIG_MODULES
    while (!loader_done && get_ms_clock() - start < 500)
        msleep(10);
    if (!loader_done)
        boot_mark("module wait timeout", "");
#endif
}

void boot_mark(const char *stage, const char *name)
{
    int ms = get_ms_clock();
    uint32_t irq = cli();
    int i = stamp_count++;
    if (i < (int) COUNT(stamps))
        stamps[i] = (struct boot_stamp){ ms, stage, name };
    sei(irq);
}

void boot_wait_menu(void)
{
    if (menu_start && take_semaphore(menu_start, 2000) == 0)
        return;
    while (!ml_started)
        msleep(100);
}

/* Reuse the GUI log buffer after writing it. Modules may still be
 * loading, so read only the immutable prefix captured at save time. */
static void save_boot_times(FILE *file, char *buf, int size)
{
    uint32_t irq = cli();
    int total = stamp_count;
    sei(irq);
    int n = MIN(total, (int) COUNT(stamps));
    int len = snprintf(buf, size, "\nBoot timing (ms) FASTBOOT=%d dropped=%d\n",
                       fast_boot, total - n);
    for (int i = 0; i < n; i++)
    {
        if (size - len < 128)
        {
            FIO_WriteFile(file, buf, len);
            len = 0;
        }
        struct boot_stamp *st = &stamps[i];
        len += snprintf(buf + len, size - len, "%d %s %s\n",
                        st->ms, st->stage, st->name);
    }
    FIO_WriteFile(file, buf, len);
}

void boot_event_record(int kind, int type, int param, void *obj, int arg)
{
    uint32_t irq = cli();
    int n = boot_evt_count;
    if (n > 0 &&
        boot_evt[n-1].kind == kind && boot_evt[n-1].type == type &&
        boot_evt[n-1].param == param && boot_evt[n-1].arg == arg &&
        type != 0)
    {
        /* Canon posts long runs of identical non-button events at boot
         * (hundreds of type 4 with consecutive obj pointers); fold them,
         * keeping the first obj. Button events (type 0) are never folded. */
        boot_evt[n-1].repeat++;
    }
    else if (n < (int) COUNT(boot_evt))
    {
        boot_evt[n].kind = kind;
        boot_evt[n].type = type;
        boot_evt[n].param = param;
        boot_evt[n].obj = (uint32_t) obj;
        boot_evt[n].arg = arg;
        boot_evt[n].repeat = 0;
        boot_evt_count = n + 1;
    }
    else
    {
        boot_evt_dropped++;
    }
    sei(irq);
}

static const char *boot_event_kind_name(int kind)
{
    switch (kind)
    {
        case BOOT_EVT_GUI:          return "gui";
        case BOOT_EVT_SET_HW:       return "SET press, switch-shaped -> skip request";
        case BOOT_EVT_SET_OTHER:    return "SET code, NOT switch-shaped -> to Canon";
        case BOOT_EVT_SET_RELEASE:  return "SET release -> skip request cleared";
        case BOOT_EVT_INIT_START:   return "my_big_init_task start";
        case BOOT_EVT_DECISION:     return "decision (param=request arg=REQUIRE.SET)";
        case BOOT_EVT_ML_STARTED:   return "ml_started";
    }
    return "?";
}

static void boot_event_save(const char *filename, const char *outcome)
{
    static char buf[14336];
    int len = 0;
    int count = boot_evt_count;

    len += snprintf(buf + len, sizeof(buf) - len,
        "5D4 boot GUI events: %s\n"
        "fields: type param obj arg (button events are type 0)\n"
        "physical SET press = type 0 param 4 obj 0 arg 1 "
        "(bindReceiveSwitch FE10A1AA -> GUI_Control FE1718EE)\n"
        "records %d, dropped %d\n\n",
        outcome, count, boot_evt_dropped);

    for (int i = 0; i < count && len < (int) sizeof(buf) - 128; i++)
    {
        len += snprintf(buf + len, sizeof(buf) - len,
            "%03d type=%d param=0x%x obj=0x%x arg=0x%x x%d  %s\n",
            i, boot_evt[i].type, boot_evt[i].param,
            boot_evt[i].obj, boot_evt[i].arg, boot_evt[i].repeat + 1,
            boot_event_kind_name(boot_evt[i].kind));
    }

    FILE *file = FIO_CreateFile(filename);
    if (file)
    {
        FIO_WriteFile(file, buf, len);
        if (ml_started)
            save_boot_times(file, buf, sizeof(buf));
        FIO_CloseFile(file);
    }
}

static void boot_event_save_task(void *unused)
{
    /* let the first seconds of GUI traffic after ML start land in the log */
    msleep(3000);
    boot_event_save("ML/LOGS/BOOTEVT.LOG", "ML loaded");
}
#endif

#if defined(CONFIG_AUTOBACKUP_ROM)

#define BACKUP_BLOCKSIZE 0x00100000

static void backup_region(char *file, uint32_t base, uint32_t length)
{
    FILE *handle = NULL;
    uint32_t size = 0;
    uint32_t pos = 0;

    if (base == 0 || length == 0)
        return;

    /* already backed up that region? */
    if((FIO_GetFileSize( file, &size ) == 0) && (size == length) )
    {
        return;
    }
    
    /* no, create file and store data */

    void* buf = malloc(BACKUP_BLOCKSIZE);
    if (!buf) return;

    handle = FIO_CreateFile(file);
    if (handle)
    {
      while(pos < length)
      {
         uint32_t blocksize = BACKUP_BLOCKSIZE;
        
          if(length - pos < blocksize)
          {
              blocksize = length - pos;
          }
          
          /* copy to RAM before saving, because ROM is slow and may interfere with LiveView */
          memcpy(buf, &((uint8_t*)base)[pos], blocksize);
          
          FIO_WriteFile(handle, buf, blocksize);
          pos += blocksize;
      }
      FIO_CloseFile(handle);
    }
    
    free(buf);
}

static void backup_rom_task()
{
    backup_region("ML/LOGS/ROM1.BIN", ROM1_ADDR, ROM1_SIZE);
    backup_region("ML/LOGS/ROM0.BIN", ROM0_ADDR, ROM0_SIZE);
}
#endif

#ifdef CONFIG_HELLO_WORLD

static void draw_test_pattern(int colour)
{
    uint8_t *b = bmp_vram();

    // draw a rectangle on the exact visible border
    for (int y=0; y < 480; y++)
    {
        bmp_putpixel_fast(b, 0, y, colour);
        bmp_putpixel_fast(b, 719, y, colour);
    }
    for (int x=0; x < 720; x++)
    {
        bmp_putpixel_fast(b, x, 0, colour);
        bmp_putpixel_fast(b, x, 479, colour);
    }
}

#ifdef FEATURE_VRAM_RGBA

/** kitor: This aint pretty, but we selectively call bmp init functions
 *  and run required tasks. Other solution would be to have function in bmp.c
 *  to break static scope.
 *
 * We should be safe to run them as:
 * - we are already past _mem_init()
 * - if this code runs, we successfully started ml_init task */
static void init_bmp_indexed()
{
    //first call bmp_init
    extern struct task_create _init_funcs_start[];
    extern struct task_create _init_funcs_end[];
    struct task_create * init_func = _init_funcs_start;

    for( ; init_func < _init_funcs_end ; init_func++ )
    {
        if(strcmp(init_func->name, "bmp_init") == 0)
        {
            thunk entry = (thunk) init_func->entry;
            entry();
            break;
        }
    }

    //then start redraw_task
    extern struct task_create _tasks_start[];
    extern struct task_create _tasks_end[];
    struct task_create * task = _tasks_start;

    for( ; task < _tasks_end ; task++ )
    {
        if(strcmp(task->name, "redraw_task") == 0)
        {
            task_create(
                task->name,
                task->priority,
                task->stack_size,
                task->entry,
                task->arg
            );
            break;
        }
    }
}
#endif

static void hello_world()
{
    int sig = compute_signature((uint32_t*)SIG_START, 0x10000);

    #ifdef FEATURE_VRAM_RGBA
    //kitor: see comment on init_bmp_indexed() above
    init_bmp_indexed();
    #endif

    // wait for GUI to be up
    //kitor: we already did it once in boot_post_init_task() ?!
    while (!bmp_vram_raw())
        msleep(100);

    //DryosDebugMsg(0, 15, "==== HELLO WORLD ====");
    int colour = 4;
    while(1)
    {
        bmp_printf(FONT_LARGE, 140, 50, "Hello, World!");
        bmp_printf(FONT_LARGE, 140, 400, "firmware signature = 0x%x", sig);

        if (colour == 15)
            colour = 4;
        else
            colour++;
        //DryosDebugMsg(0, 15, "display mode: %d", display_output_mode);
        DryosDebugMsg(0, 15, "colour: %d", colour);
        draw_test_pattern(colour);

        ml_refresh_display_needed = 1;
        msleep(200);
        //info_led_blink(1, 500, 500);
    }
}
#endif

#ifdef CONFIG_DUMPER_BOOTFLAG
static void dumper_bootflag()
{
    msleep(5000);
    SetGUIRequestMode(GUIMODE_PLAY);
    msleep(1000);
    bmp_fill(COLOR_BLACK, 0, 0, 720, 480);
    bmp_printf(FONT_LARGE, 50, 100, "Please wait...");
    msleep(2000);

    if (CURRENT_GUI_MODE != GUIMODE_PLAY)
    {
        bmp_printf(FONT_LARGE, 50, 150, "Hudson, we have a problem!");
        return;
    }
    
    /* this requires CONFIG_AUTOBACKUP_ROM */
    bmp_printf(FONT_LARGE, 50, 150, "ROM Backup...");
    backup_rom_task();

    // do not try to enable bootflag in LiveView, or during sensor cleaning (it will fail while writing to ROM)
    // no check is done here, other than a large delay and doing this while in Canon menu
    // todo: check whether the issue is still present with interrupts disabled
    bmp_printf(FONT_LARGE, 50, 200, "EnableBootDisk...");
    uint32_t old = cli();
    call("EnableBootDisk");
    sei(old);

    bmp_printf(FONT_LARGE, 50, 250, ":)");
}
#endif

static void led_fade(int arg1, void * on)
{
    /* emulate a fade-out PWM using a HPTimer */
    static int k = 16000;
    if (k > 0)
    {
        if (on)
            _card_led_on();
        else
            _card_led_off();
        int next_delay = (on ? k : 16000 - k);   /* cycle: 16000 us => 62.5 Hz */
        SetHPTimerNextTick(arg1, next_delay, led_fade, led_fade, (void *) !on);
        k -= MAX(16, k/32);  /* adjust fading speed and shape here */
    }
}

#ifdef CONFIG_5D4
extern void bmp_init(void *unused);
static int startup_message_width;
static int startup_message_done;

static void show_startup_message(void *unused)
{
    const uint32_t font = FONT(FONT_MED, COLOR_WHITE, COLOR_BLACK);

    while (1)
    {
        AcquireRecursiveLock(bmp_lock, 0);
        if (startup_message_done)
        {
            ReleaseRecursiveLock(bmp_lock);
            return;
        }
        if (DISPLAY_IS_ON)
        {
            startup_message_width = bmp_printf(font, 24, 40, "Magic Lantern loading...");
            refresh_yuv_from_rgb();
        }
        ReleaseRecursiveLock(bmp_lock);
        msleep(100);
    }
}

static void clear_startup_message(void)
{
    BMP_LOCK(
        startup_message_done = 1;
        if (startup_message_width)
        {
            bmp_fill(0, 24, 40, (startup_message_width + 3) & ~3, fontspec_height(FONT_MED));
            if (DISPLAY_IS_ON)
                refresh_yuv_from_rgb();
        }
    )
}
#endif

#ifdef CONFIG_5D4
/* The GUI task has returned from EndGuiInit, but button events can
 * still be queued. Only prepare read-only assets on an unambiguous SD
 * boot. Leave card warnings and all hooks until after the normal gate. */
static void prepare_boot_assets(void)
{
    if (get_ml_card()->drive_letter[0] != 'B' ||
        !is_file("B:/autoexec.bin") || !is_dir("B:/ML") || is_dir("A:/ML") ||
        !fast_boot_enabled() || magic_off_request ||
        config_flag_file_setting_load("ML/SETTINGS/REQUIRE.SET"))
        return;

    boot_mark("prefetch fonts", "");
    _load_fonts(); /* idempotent */
    boot_mark("prefetch done", "");
}

#ifdef CONFIG_MODULES
static void prepare_during_property_wait(void)
{
    int start = get_ms_clock();
    module_prepare_startup();
    /* Leave the entire startup key/preset selection window intact. */
    int preset = config_flag_file_setting_load("ML/SETTINGS/CURRENT.SET");
    while (1)
    {
        int elapsed = get_ms_clock() - start;
        if (elapsed >= 200)
        {
            boot_mark("property window elapsed", preset ? "preset" : "full");
            return;
        }
        if (!preset && elapsed >= 100 && boot_properties_ready())
        {
            boot_mark("mode and card ready", "");
            return;
        }
        msleep(10);
    }
}
#endif
#endif

/* This runs ML initialization routines and starts user tasks.
 * Unlike init_task, from here we can do file I/O and others.
 */
static void my_big_init_task()
{
#ifdef CONFIG_5D4
    _mem_init();
    if (!set_window_closed && boot_gui_ready)
        prepare_boot_assets();
    while (!set_window_closed)
        msleep(10);
    boot_event_record(BOOT_EVT_INIT_START, 0, 0, 0, 0);
#endif
    boot_mark("ml_init", "");
#ifndef CONFIG_5D4
    _mem_init();
#endif
    _find_ml_card();
    boot_mark("card ready", "");

    /* should we require SET for loading ML, or not? */
    extern int _set_at_startup;
    _set_at_startup = config_flag_file_setting_load("ML/SETTINGS/REQUIRE.SET");

#ifdef CONFIG_5D4
    boot_event_record(BOOT_EVT_DECISION, 0, magic_off_request, 0, _set_at_startup);
#endif

    // at this point, gui_main_task should be started and should be able to tell whether SET was pressed at startup
    if (magic_off_request != _set_at_startup)
    {
    #ifdef CONFIG_5D4
        boot_event_save("ML/LOGS/BOOTSKIP.LOG",
            _set_at_startup ? "ML NOT loaded (REQUIRE.SET present, SET not held)"
                            : "ML NOT loaded (SET held at startup)");
    #endif
        /* should we bypass loading ML? */
        /* (pressing SET after this point will be ignored) */
        magic_off = 1;

    #if defined(CONFIG_ADDITIONAL_VERSION)
        /* fixme: enable on all models */
        extern char additional_version[];
        additional_version[0] = '-';
        additional_version[1] = 'm';
        additional_version[2] = 'l';
        additional_version[3] = '-';
        additional_version[4] = 'o';
        additional_version[5] = 'f';
        additional_version[6] = 'f';
        additional_version[7] = '\0';
    #endif

        /* some very basic feedback - fade out the SD led */
        SetHPTimerAfterNow(1000, led_fade, led_fade, 0);

        /* do not continue loading ML */
        return;
    }

#if defined(CONFIG_MMU_REMAP) && defined(CONFIG_RPC)
    int err = apply_normal_patches();
    if (err < 0)
        qprintf("Error from apply_normal_patches: %d\n", err);
#endif

#ifdef CONFIG_5D4
    fast_boot = fast_boot_enabled();
    if (fast_boot)
    {
        menu_start = create_named_semaphore("ml_menu_start", SEM_CREATE_LOCKED);
        if ((uintptr_t) menu_start & 1)
            menu_start = NULL;
    }
#endif
    boot_mark("fonts begin", "");
    _load_fonts();
    boot_mark("fonts ready", "");

    // SJE not sure on best place to do this.  Before HELLO_WORLD is nice
    // if possible, needs to be after DryOS inits task scheduler.  I assume
    // that has happened but don't know how to check.
    //
    // DryOS keeps task structs in an array, the first task is created
    // very early and never removed (the "idle" task).  TaskId is index
    // into the array, so we can find first item knowing any other.
    first_task = current_task->self - ((current_task->taskId & 0xffff) - 1);

#ifdef CONFIG_HELLO_WORLD
    hello_world();
    return;
#endif

#ifdef CONFIG_DUMPER_BOOTFLAG
    dumper_bootflag();
    return;
#endif

#ifdef CONFIG_5D4
    if (fontspec_font(FONT_MED)->bitmap)
    {
        bmp_init(NULL);
        task_create_optional("ml_boot_msg", 0x1e, 0x2000, show_startup_message, NULL);
    }
#endif

#ifdef CONFIG_XF605
    uart_printf("hello from ML, before early tasks");
#endif

    call("DisablePowerSave");
    _ml_cbr_init();
    menu_init();
    boot_mark("menu initialized", "");
    debug_init();
    call_init_funcs(); // among other things, this initialises modules
    boot_mark("init functions done", "");
#if defined(CONFIG_5D4) && defined(CONFIG_MODULES)
    if (fast_boot)
        prepare_during_property_wait();
    else
#endif
        msleep(200);

#ifdef CONFIG_XF605
    uart_printf("hello from ML, after early tasks");
#endif

    #if defined(CONFIG_AUTOBACKUP_ROM) && !defined(CONFIG_QEMU)
    /* backup ROM first time to be prepared if anything goes wrong. choose low prio */
    /* On 5D3, this needs to run after init functions (after card tests) */
    task_create("ml_backup", 0x1f, 0x4000, backup_rom_task, 0 );
    #endif

    /* Read ML config. if feature disabled, nothing happens */
    boot_mark("config begin", "");
    config_load();
    boot_mark("config loaded", "");
    
    debug_init_stuff();

    #ifdef FEATURE_GPS_TWEAKS
    gps_tweaks_startup_hook();
    #endif

    _hold_your_horses = 0; // config read, other overriden tasks may start doing their job

    // Create all of our auto-create tasks, defined via TASK_CREATE()
    extern struct task_create _tasks_start[];
    extern struct task_create _tasks_end[];
    struct task_create * task = _tasks_start;

    int ml_tasks = 0;
    for( ; task < _tasks_end ; task++ )
    {
#if defined(POSITION_INDEPENDENT)
        task->name = PIC_RESOLVE(task->name);
        task->entry = PIC_RESOLVE(task->entry);
        task->arg = PIC_RESOLVE(task->arg);
#endif
        task_create(
            task->name,
            task->priority,
            task->stack_size,
            task->entry,
            task->arg
        );
        ml_tasks++;
    }
    
    boot_mark("tasks created", "");
#ifdef CONFIG_5D4
    settle_startup();
#else
    msleep(500);
#endif
    boot_mark("settle done", "");
#ifdef CONFIG_XF605
    uart_printf("hello from ML, after late tasks");
#endif

#ifdef CONFIG_5D4
    if (fontspec_font(FONT_MED)->bitmap)
        clear_startup_message();
#endif
    ml_started = 1;
    boot_mark("ml_started", "");
#ifdef CONFIG_5D4
    if (menu_start)
        give_semaphore(menu_start);
    boot_event_record(BOOT_EVT_ML_STARTED, 0, 0, 0, 0);
    task_create_optional("boot_evt_save", 0x1f, 0x1000, boot_event_save_task, NULL);
#endif
}

/** Blocks execution until config is read */
void hold_your_horses()
{
    while (_hold_your_horses)
    {
        msleep( 100 );
    }
}

/**
 * Custom assert handler - intercept ERR70 and try to save a crash log.
 * Crash log should contain Canon error message.
 */
static char assert_msg[512] = "";
static int (*old_assert_handler)(char*,char*,int,int) = 0;
const char* get_assert_msg() { return assert_msg; }

static int my_assert_handler(char* msg, char* file, int line, int arg4)
{
    if (msg == NULL)
        msg = "nullptr";

    uint32_t lr = read_lr();

#ifdef CONFIG_DIGIC_678X
    // compiler warning on unused len
    snprintf(assert_msg, sizeof(assert_msg),
#else
    int len = snprintf(assert_msg, sizeof(assert_msg), 
#endif
        "ASSERT: %s\n"
        "at %s:%d, %s:%x\n"
        "lv:%d mode:%d\n\n", 
        msg, 
        file, line, get_current_task_name(), lr,
        lv, shooting_mode
    );
// SJE FIXME: assert handling is buggy on modern Digic.
// Disable some of it here and do quick hack output:
#ifdef CONFIG_DIGIC_678X
    uart_printf("[SJE] my_assert_msg: %s", assert_msg);
#else
    backtrace_getstr(assert_msg + len, sizeof(assert_msg) - len);
#endif
    request_crash_log(1);
    return old_assert_handler(msg, file, line, arg4);
}

void ml_assert_handler(char* msg, char* file, int line, const char* func)
{
    int len = snprintf(assert_msg, sizeof(assert_msg), 
        "ML ASSERT:\n%s\n"
        "at %s:%d (%s), task %s\n"
        "lv:%d mode:%d\n\n", 
        msg, 
        file, line, func, get_current_task_name(), 
        lv, shooting_mode
    );
// SJE FIXME: assert handling is buggy on modern Digic.
// Disable some of it here and do quick hack output:
#ifdef CONFIG_DIGIC_678X
    uart_printf("[SJE] ml_assert_msg: %s", assert_msg);
#endif
    backtrace_getstr(assert_msg + len, sizeof(assert_msg) - len);
    request_crash_log(2);
}

void ml_crash_message(char* msg)
{
    snprintf(assert_msg, sizeof(assert_msg), "%s", msg);
    request_crash_log(1);
}

#ifdef CONFIG_RPC
uint32_t is_cpu1_ready = 0;
static void cpu1_ready(void)
{
    is_cpu1_ready = 1;
}
#endif

/* called before Canon's init_task */
void boot_pre_init_task()
{
#ifdef CONFIG_5D4
    usb_hold_prepare();
#endif
#ifdef CONFIG_5D4_MPU_BOOT_LOG
    pre_isr_hook = mpu_boot_pre_isr;
    post_isr_hook = mpu_boot_post_isr;
#endif
#if defined(CONFIG_HELLO_WORLD) || defined(CONFIG_DUMPER_BOOTFLAG)
    // don't hook
#else
    // normally, we create sems via INIT_FUNC macro,
    // but that happens via tasks, which is later than we need
    // for early MMU remapping.
    #if defined(CONFIG_RPC)
    RPC_sem = create_named_semaphore("RPC", SEM_CREATE_UNLOCKED);
    #endif
    #if defined(CONFIG_MMU_REMAP)
    if (mmu_init() < 0)
        DryosDebugMsg(0, 15, "ERROR doing mmu_init()");
    #endif
    // Install our task creation hooks
    qprint("[BOOT] installing task dispatch hook at "); qprintn((int)&task_dispatch_hook); qprint("\n");
    DryosDebugMsg(0, 15, "replacing task_dispatch_hook");
    task_dispatch_hook = my_task_dispatch_hook;
    #ifdef CONFIG_TSKMON
    tskmon_init();
    #endif
#endif
}

/* called right after Canon's init_task, while their initialization continues in background */
void boot_post_init_task(void)
{
#ifdef CONFIG_5D4_MPU_BOOT_LOG
    task_create("mpu_boot_save", 0x1e, 0x1000, mpu_boot_save_task, 0);
#endif
#ifdef CONFIG_5D4
    boot_mark("post init", "");
    task_create("usb_hold", 0x1e, 0x1000, usb_hold_task, 0);
#endif
#if defined(CONFIG_PLATFORM_POST_INIT)
    platform_post_init();
#endif
#if defined(CONFIG_CRASH_LOG)
    // decompile TH_assert to find out the location
    old_assert_handler = (void*)MEM(DRYOS_ASSERT_HANDLER);
    *(void**)(DRYOS_ASSERT_HANDLER) = (void*)my_assert_handler;
#endif // (CONFIG_CRASH_LOG)

    DebugMsg( DM_MAGIC, 3, "Magic Lantern %s (%s)",
        build_version,
        build_id
    );

    DebugMsg( DM_MAGIC, 3, "Built on %s by %s",
        build_date,
        build_user
    );

// kitor: on D678 this gets executed before value
//        is updated with running fw version
#if defined(CONFIG_ADDITIONAL_VERSION)
    // Re-write the version string.
    // Don't use strcpy() so that this can be done
    // before strcpy() or memcpy() are located.
    extern char additional_version[];
    additional_version[0] = '-';
    additional_version[1] = 'm';
    additional_version[2] = 'l';
    additional_version[3] = '-';
    additional_version[4] = build_version[0];
    additional_version[5] = build_version[1];
    additional_version[6] = build_version[2];
    additional_version[7] = build_version[3];
    additional_version[8] = build_version[4];
    additional_version[9] = build_version[5];
    additional_version[10] = build_version[6];
    additional_version[11] = build_version[7];
    additional_version[12] = build_version[8];
    additional_version[13] = '\0';
#endif

#ifdef CONFIG_RPC
    // Get cpu1 to flag when it's fully active,
    // this proves SGI handlers are usable, so we can use request_RPC()
    task_create_ex(NULL, 0x10, 0x200, cpu1_ready, NULL, 1);
#endif

    #ifdef CONFIG_5D4
    /* Movie Live View can start before Canon exposes a GUI bitmap surface.
     * The display task acquires it when it becomes available. */
    rgb_vram_preinit();
    #else
    #ifdef FEATURE_VRAM_RGBA
    while (!rgb_vram_preinit())
        msleep(100);
    #endif

    // wait for firmware to initialize
    while (!bmp_vram_raw())
        msleep(100);
    #endif
    
    // wait for overriden gui_main_task (but use a timeout so it doesn't break if you disable that for debugging)
#ifdef CONFIG_5D4
    int launched = 0;
#endif
    boot_mark("GUI wait", "");
#ifdef CONFIG_5D4
    /* With CF and SD cards in, Canon's GUI starts only after about 6 s. ML must
     * not start before it: that asserts (KerQueue.c:522, Err 70). */
    const int gui_wait_steps = 1200;
#else
    const int gui_wait_steps = 50;
#endif
    for (int i = 0; i < gui_wait_steps; i++)
    {
#ifdef CONFIG_5D4
        if (!launched && boot_gui_ready)
        {
            task_create("ml_init", 0x1e, 0x4000, my_big_init_task, 0);
            launched = 1;
        }
#endif
        if (ml_gui_initialized)
            break;
        msleep(50);
    }
    boot_mark("GUI wait end", ml_gui_initialized ? "ready" : "timeout");
    msleep(50);

#ifdef CONFIG_5D4
    set_window_closed = 1;
    if (launched)
        return;
    if (!ml_gui_initialized)
    {
        /* Leave the camera to Canon instead of starting ML too early. */
        magic_off = 1;
        return;
    }
#endif
    task_create("ml_init", 0x1e, 0x4000, my_big_init_task, 0 );

    return;
}
