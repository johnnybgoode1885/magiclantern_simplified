#ifndef HDRPLUS_CARD_H
#define HDRPLUS_CARD_H

/* Card transfers that run while the merge computes. A small task does one
 * after the other. All buffers must be fit for card transfers and stay
 * untouched until card_wait. */
enum { CARD_SOURCE, CARD_READ, CARD_WRITE, CARD_KINDS, CARD_THEN };     /* the last: only then */

struct card_move
{
    FILE *file;
    uint8_t *data;
    uint32_t offset;        /* for reads. Writes go to the end. */
    unsigned bytes;
    int kind, ok, running;
    volatile int over;      /* ok is known, card_wait does not wait */
    int (*then)(void *context);     /* done right after it by the same task, NULL: nothing */
    void *context;
    struct semaphore *done;
};

/* One written and one read ahead at a time. */
static struct card_move card_written = { .ok = 1 }, card_ahead = { .ok = 1 };
static struct msg_queue *card_queue;


static int card_do(struct card_move *m)
{
    int ok;
    if (m->kind == CARD_THEN)
        return m->then(m->context);
    if (m->kind == CARD_WRITE)
        ok = FIO_WriteFile(m->file, m->data, m->bytes) == (int)m->bytes;
    else
        ok = FIO_SeekSkipFile(m->file, m->offset, SEEK_SET) == m->offset &&
             FIO_ReadFile(m->file, m->data, m->bytes) == (int)m->bytes;
    return ok && (!m->then || m->then(m->context));
}

static volatile int card_active;
static struct card_move card_stop;

static void card_task(void *unused)
{
    for (;;)
    {
        struct card_move *m = NULL;
        if (msg_queue_receive(card_queue, &m, 0) || !m)
            continue;
        if (m == &card_stop) break;
        m->ok = card_do(m);
        m->over = 1;
        give_semaphore(m->done);
    }
    card_active = 0;
}

/* Only the queue and semaphores are reused. Each worker retires after its
 * final transfer. If no task slot is available, use synchronous transfers. */
static void card_prepare(void)
{
    static int tried;
    if (!tried)
    {
        tried = 1;
        card_written.done = create_named_semaphore("hdrp_out", SEM_CREATE_LOCKED);
        card_ahead.done = create_named_semaphore("hdrp_in", SEM_CREATE_LOCKED);
        card_queue = msg_queue_create("hdrp_card", 4);
        if (!card_written.done || (uintptr_t)card_written.done & 1 || !card_ahead.done ||
            (uintptr_t)card_ahead.done & 1 || (uintptr_t)card_queue & 1)
            card_queue = NULL;
    }
    card_active = card_queue && task_create_optional("hdrp_card", 0x1b, 0x4000, card_task, NULL);
    card_written.ok = card_ahead.ok = 1;
}

/* Returns whether the last transfer of m went well. */
static int card_wait(struct card_move *m)
{
    if (m->running)
    {
        take_semaphore(m->done, 0);
        m->running = 0;
    }
    return m->ok;
}

static void card_finish(void)
{
    card_wait(&card_written);
    card_wait(&card_ahead);
    if (!card_active) return;
    while (msg_queue_post(card_queue, (uint32_t)(uintptr_t)&card_stop)) msleep(2);
    while (card_active) msleep(2);
}

/* Gives m to the task. Returns 0 if that fails: then nothing happens to it. */
static int card_post(struct card_move *m)
{
    m->running = 1;
    m->over = 0;
    if (card_active && !msg_queue_post(card_queue, (uint32_t)(uintptr_t)m))
        return 1;
    m->running = 0;
    return 0;
}

/* m must not be running. */
static void card_start(struct card_move *m, int kind, FILE *file, uint32_t offset, void *data, unsigned bytes)
{
    m->kind = kind;
    m->file = file;
    m->offset = offset;
    m->data = data;
    m->bytes = bytes;
    if (card_post(m))
        return;
    m->ok = card_do(m);
}

/* A read that is needed now. The task does this too: the merge itself runs
 * behind all others, which made its own reads take twice as long. */
static int card_read(int kind, FILE *file, uint32_t offset, void *data, unsigned bytes)
{
    card_wait(&card_ahead);
    card_start(&card_ahead, kind, file, offset, data, bytes);
    return card_wait(&card_ahead);
}

/* The source is read in order, so the next part can come early. */
struct card_source
{
    FILE *file;
    uint32_t size, start;   /* start and held describe data */
    unsigned held;
    uint8_t *data, *next;   /* CARD_PART bytes each */
};
enum { CARD_PART = 262144 };

static int card_fetch(struct card_source *in, uint32_t offset, void *out, unsigned count)
{
    if (!count || count > CARD_PART || offset > in->size || count > in->size - offset)
        return 0;
    if (offset < in->start || offset + count > in->start + in->held)
    {
        const int expected = card_ahead.bytes && card_ahead.file == in->file && card_ahead.offset == offset;
        const int ok = card_wait(&card_ahead);
        const unsigned n = in->size - offset < CARD_PART ? in->size - offset : CARD_PART;
        in->held = 0;
        if (expected)
        {
            uint8_t *const swap = in->data;
            if (!ok) return 0;
            in->data = in->next;
            in->next = swap;
        }
        else if (!card_read(CARD_SOURCE, in->file, offset, in->data, n))
            return 0;
        in->start = offset;
        in->held = n;
        /* Where the first request that does not fit will start. */
        const uint32_t then = offset + n / count * count;
        card_ahead.bytes = 0;
        if (count > 512 && then < in->size)
            card_start(&card_ahead, CARD_SOURCE, in->file, then, in->next,
                       in->size - then < CARD_PART ? in->size - then : CARD_PART);
    }
    hd_copy(out, in->data + offset - in->start, count);
    return 1;
}

/* Before the source is closed. */
static void card_forget(struct card_source *in)
{
    card_wait(&card_ahead);
    card_ahead.bytes = 0;
    card_ahead.ok = 1;
    in->held = 0;
}

#endif
