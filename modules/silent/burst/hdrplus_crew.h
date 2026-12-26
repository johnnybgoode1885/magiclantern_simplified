#include "../../../src/rom_guard_5d4.h"
#ifndef HDRPLUS_CREW_H
#define HDRPLUS_CREW_H

/* The 5D4's second ARM core helps with the merge, firmware 1.3.3. In photo
 * mode Canon leaves it almost idle. It has its own system, so a task has to be
 * created over there: for one moment its handler for the command "clean your
 * cache" points to crew_hook. Any failure before the task runs leaves the work to this core.
 *
 * The cores don't see each other's caches. What both write goes through
 * uncached words, and each empties its cache around every piece of work.
 * There are no ldrex and strex for memory both use. */
enum
{
    CREW_HOOK = 0x01d1cb48,     /* memory of the second core */
    CREW_STOCK = 0x01ba2b45,    /* what it holds */
    CREW_REPLY = 0x6200,        /* the semaphore for the answer, on this core */
    CREW_CREATE = 0x80003831,   /* task_create over there */
    CREW_STACK = 0x4000,
    CREW_PRIORITY = 0x1e,       /* behind all of Canon's */
    CREW_MAIL = 64 * 4096,      /* bytes of messages */
    CREW_START = 1000000,       /* us */
    CREW_WAIT = 30000000,
    CREW_BLOCKS = 64,
};

/* Uncached. The first five words are used by the code below. */
struct crew
{
    volatile uint32_t arm;          /* 00: create the task now */
    volatile uint32_t hits;         /* 04 */
    volatile uint32_t id;           /* 08 */
    uint32_t entry;                 /* 0c */
    void (*work)(struct crew *);    /* 10 */
    volatile uint32_t ready, quit, gone;
    volatile uint32_t turn, wants[2], next;                 /* the lock, and what it protects */
    volatile uint32_t order, done;                          /* order counts, done follows */
    hq_part_fn *volatile part;
    void *volatile job;
    volatile uint32_t blocks;
    volatile uint32_t helped;       /* blocks done over there */
    char name[8];
    volatile uint32_t full[CREW_BLOCKS];    /* blocks of the result that are done */
};
_Static_assert(offsetof(struct crew, work) == 0x10, "used in crew_code");

extern const uint32_t crew_code[], crew_hook[], crew_entry[], crew_end[];
asm (
    ".pushsection .text\n\t"
    ".syntax unified\n\t"
    ".thumb\n\t"
    ".balign 32\n"
    "crew_code: .word 0\n"                  /* struct crew */
    "crew_stock: .word 0x01ba2b45\n"
    /* In the system task of the second core, from uncached memory, instead of
     * Canon's handler (r0, r1), which then runs as usual. */
    ".thumb_func\n"
    "crew_hook:\n\t"
    "push    {r0, r1, r4, lr}\n\t"
    "ldr     r4, crew_code\n\t"
    "ldr     r2, [r4, #4]\n\t"
    "adds    r2, r2, #1\n\t"
    "str     r2, [r4, #4]\n\t"
    "ldr     r2, [r4]\n\t"
    "cbz     r2, 1f\n\t"
    "movs    r2, #0\n\t"
    "str     r2, [r4]\n\t"
    "dsb\n\t"
    "sub     sp, sp, #8\n\t"
    "str     r4, [sp]\n\t"                  /* (name, priority, stack, entry, argument) */
    "add     r0, r4, #72\n\t"
    "mov     r1, #0x1e\n\t"
    "mov     r2, #0x4000\n\t"
    "ldr     r3, [r4, #0x0c]\n\t"
    "movw    r12, #0x3831\n\t"
    "movt    r12, #0x8000\n\t"
    "blx     r12\n\t"
    "add     sp, sp, #8\n\t"
    "str     r0, [r4, #8]\n\t"
    "dsb\n"
    "1:\n\t"
    "pop     {r0, r1, r4, lr}\n\t"
    "ldr.w   pc, crew_stock\n"
    /* The task. The instructions it goes on with are in the module. */
    ".balign 4\n\t"
    ".thumb_func\n"
    "crew_entry:\n\t"
    "mov     r1, #0\n\t"
    "dsb\n\t"
    "mcr     p15, 0, r1, c7, c5, 0\n\t"
    "mcr     p15, 0, r1, c7, c5, 6\n\t"
    "dsb\n\t"
    "isb\n\t"
    "ldr.w   pc, [r0, #0x10]\n\t"
    ".balign 4\n\t"
    ".arm\n"
    "crew_end:\n\t"
    ".popsection");
_Static_assert(offsetof(struct crew, name) == 72, "used in crew_code");
_Static_assert(CREW_PRIORITY == 0x1e && CREW_STACK == 0x4000, "used in crew_code");

static struct crew *crew;           /* stays for the next merge */
/* Memory that both cores see at the same address, and can run code from. */
static int crew_sees(const void *p) { return (uint32_t)p >= 0x4000 && (uint32_t)p < 0x40000000; }

static volatile int crew_lost;      /* it may still be at work: its memory must stay */
static uint32_t crew_waited;        /* us, for the other one's last block */
static unsigned crew_step;          /* how far the start came, for the log */

static inline void crew_sync(void) { asm volatile ("dsb" : : : "memory"); }

/* Write back and forget the whole data cache of the core that runs this. */
static inline void crew_cache_out(void)
{
    crew_sync();
    for (uint32_t way = 0; way < 4; way++)
        for (uint32_t set = 0; set < 128; set++)
            asm volatile ("mcr p15, 0, %0, c7, c14, 2" : : "r" (way << 30 | set << 5));
    crew_sync();
}

/* The second core did not come back. It ends when it can, and this one alone
 * takes no more work. */
static void crew_give_up(void)
{
    crew_lost = 1;
    crew->arm = 0;
    crew->quit = 1;
    crew->wants[0] = 0;             /* it must not wait for this one */
    crew_sync();
}

/* Counts from a time on. */
static inline int crew_late(uint32_t from, uint32_t limit) { return (uint32_t)get_us_clock() - from > limit; }

/* The next block, or one that does not exist. Peterson's lock for two. */
static inline unsigned crew_claim(struct crew *c, unsigned me)
{
    c->wants[me] = 1;
    crew_sync();
    c->turn = !me;
    crew_sync();
    for (uint32_t from = 0, n = 0; c->wants[!me] && c->turn == !me; n++)
    {
        crew_sync();
        if (me || n & 1023) continue;
        if (!n) from = (uint32_t)get_us_clock();
        else if (crew_late(from, CREW_WAIT))
        {
            crew_give_up();
            return c->blocks;
        }
    }
    crew_sync();
    const unsigned block = c->next;
    if (block < c->blocks) c->next = block + 1;
    crew_sync();
    c->wants[me] = 0;
    crew_sync();
    return block;
}

/* On the second core. No libraries, no Canon functions, no static data. */
static __attribute__((noinline)) void crew_second(struct crew *c)
{
    unsigned seen = 0;
    c->ready = 1;
    crew_sync();
    while (!c->quit)
    {
        if (c->order == seen)
        {
            for (int i = 0; i < 200; i++) asm volatile ("nop");     /* leave the bus alone */
            continue;
        }
        seen = c->order;
        crew_cache_out();
        hq_part_fn *const part = c->part;
        for (unsigned block; (block = crew_claim(c, 1)) < c->blocks; c->helped++) part(c->job, block, 1);
        crew_cache_out();
        c->done = seen;
        crew_sync();
    }
    c->gone = 1;
    crew_sync();
}

/* Canon's command for one harmless line, sent and answered as Canon does. 0:
 * no answer, which may still come. */
static int crew_send(uint8_t *mail, unsigned k)
{
    uint32_t (*const create)(const char *, int) = (void *)0xfe4351c4;
    int (*const take)(uint32_t, int) = (void *)0xfe4351fc;
    void (*const drop)(uint32_t) = (void *)0xfe4351cc;
    void (*const send)(uint32_t, uint32_t, uint32_t) = (void *)0xfe48cdcf;
    /* 4 KB apart they all want the place in the cache that holds the pointer,
     * so the second core reads it again after a few. */
    const uint32_t at = (((uint32_t)CACHEABLE(mail) + 4095) & ~4095u) + (CREW_HOOK & 0xfe0) + k % (CREW_MAIL / 4096 - 2) * 4096;
    volatile uint32_t *const message = (volatile uint32_t *)UNCACHEABLE(at);
    const uint32_t before = CHIP_AT(CREW_REPLY), answer = create("hdrp_crew", 0);
    if (!answer || answer & 1) return 0;
    message[0] = at;
    message[1] = 32;
    CHIP_AT(CREW_REPLY) = answer;
    crew_sync();
    send(1, 2, at);
    if (take(answer, 1000)) return 0;
    if (CHIP_AT(CREW_REPLY) == answer) CHIP_AT(CREW_REPLY) = before;
    drop(answer);
    return 1;
}

/* Creates the task. mail: CREW_MAIL bytes for the moment, nothing of them in
 * the cache. Returns whether the second core helps. */
static int crew_start(uint8_t *mail)
{
    crew_step = 1;
    if (crew_lost || lv || RECORDING || lens_info.job_state) return 0;
    if (!ML5D4_CHECK(0xfe34cc38, 0x9aaf2bc4u) || !ML5D4_CHECK(0xfe858dd8, 0x6375502bu) || CHIP_OTHER(CREW_HOOK) != CREW_STOCK ||
        CHIP_OTHER(CREW_STOCK & ~1) != CHIP_AT(0xfe95d1b8) || CHIP_OTHER((CREW_STOCK & ~1) + 4) != CHIP_AT(0xfe95d1bc)) return 0;
    if (!crew_sees((const void *)crew_second)) return 0;
    crew_step = 2;
    /* Canon sends the same command, with the same word for the answer, while
     * it works on a photo. */
    for (const uint32_t from = (uint32_t)get_us_clock(); !chip_ready(); msleep(20))
        if (crew_late(from, CHIP_WAIT * 1000) || photo_stopped()) return 0;
    const unsigned bytes = (uint32_t)crew_end - (uint32_t)crew_code;
    if (!crew)
    {
        uint32_t *const p = fio_malloc(sizeof(struct crew) + bytes + 96);
        if (!p || (uint32_t)p >> 28 != 4) return 0;
        crew = (struct crew *)(((uint32_t)p + 31) & ~31u);
    }
    struct crew *const c = crew;
    volatile uint32_t *const code = (volatile uint32_t *)(((uint32_t)(c + 1) + 31) & ~31u);
    crew_cache_out();               /* nothing old may be written over it later */
    memset(c, 0, sizeof(*c));
    for (unsigned i = 0; i < bytes / 4; i++) code[i] = crew_code[i];
    code[0] = (uint32_t)c;
    c->entry = (uint32_t)code + (((uint32_t)crew_entry - (uint32_t)crew_code) | 1);
    c->work = crew_second;
    memcpy(c->name, "ML", 3);
    c->arm = 1;
    crew_cache_out();               /* the module's code and data, for the other core */
    CHIP_OTHER(CREW_HOOK) = (uint32_t)code + (((uint32_t)crew_hook - (uint32_t)crew_code) | 1);
    crew_sync();
    unsigned n = 0, back = 0;
    int ok = 1;
    while (ok && !c->hits && n < 64) ok = crew_send(mail, n++);
    CHIP_OTHER(CREW_HOOK) = CREW_STOCK;
    crew_sync();
    /* An answer that did not pass our code: Canon's pointer is back for good. */
    for (; ok && back < 64; back++)
    {
        const uint32_t before = c->hits;
        ok = crew_send(mail, n + back);
        if (ok && c->hits == before) break;
    }
    crew_step = 3;
    if (!ok || back >= 64)
    {
        crew_give_up();
        return 0;
    }
    crew_step = 4;
    c->arm = 0;
    if (!c->hits || !c->id || c->id & 1) return 0;
    for (const uint32_t from = (uint32_t)get_us_clock(); !c->ready;)
        if (crew_late(from, CREW_START))
        {
            crew_step = 5;
            crew_give_up();
            return 0;
        }
    crew_step = 6;
    return 1;
}

/* Does part for all blocks with both cores. idle is called between blocks and
 * while waiting. */
static void crew_run(hq_part_fn *part, const void *job, unsigned bytes, unsigned blocks, void (*idle)(void *), void *context)
{
    /* Stays, also if the second core reads it too late. */
    static uint32_t work[HQ_WORK / 4] __attribute__((aligned(32)));
    if (crew_lost || bytes > sizeof(work)) return;
    memcpy(work, job, bytes);
    struct crew *const c = crew;
    if (!crew_sees(work) || !crew_sees((const void *)part))
    {
        for (unsigned block = 0; block < blocks; block++, idle(context)) part(work, block, 0);
        return;
    }
    c->part = part;
    c->job = work;
    c->blocks = blocks;
    c->next = 0;
    crew_cache_out();
    c->order = c->order + 1;
    crew_sync();
    for (unsigned block; (block = crew_claim(c, 0)) < blocks; idle(context)) part(work, block, 0);
    const uint32_t from = (uint32_t)get_us_clock();
    while (c->done != c->order && !crew_lost)
    {
        idle(context);
        if (crew_late(from, CREW_WAIT)) crew_give_up();
    }
    crew_waited = (uint32_t)get_us_clock() - from;
    crew_cache_out();
}

/* The task over there ends by itself. */
static void crew_stop(void)
{
    if (!crew || crew_step != 6) return;
    crew->quit = 1;
    crew_sync();
    for (const uint32_t from = (uint32_t)get_us_clock(); !crew->gone && !crew_lost;)
        if (crew_late(from, CREW_START)) crew_give_up();
    crew_step = 7;
}

#endif
