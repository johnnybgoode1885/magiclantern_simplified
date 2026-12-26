/* The camera's loader with threads: nothing may be overwritten while in use */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#define O_RDONLY 0
#define COUNT(a) (sizeof(a) / sizeof(*(a)))
#define UNCACHEABLE(x) (x)
#define ROOM_SHOTS 4
enum
{
    CARD_THEN = 4
};
struct photo_strip
{
    uint32_t at;
    unsigned bytes;
};
struct photo_job
{
    unsigned count, last;
    const char *dir, *prefix;
    struct photo_strip strip[64];
};
struct hq_job
{
    unsigned count, reference, places;
    struct
    {
        const uint32_t *at;
    } shot;
};
static unsigned hq_order(const struct hq_job *q, unsigned k) { return k; }
struct card_move
{
    int kind, ok, running;
    volatile int over;
    int (*then)(void *);
    void *context;
};
struct room
{
    unsigned pitch;
};
struct quick
{
    struct hq_job q;
    struct photo_job *job;
    int loader;
    volatile int placed, over;
    volatile unsigned ready, freed;
    unsigned next;
    uint8_t *input[2], *shot[4];
    struct room room;
    struct card_move fetch;
};
typedef struct
{
    unsigned n;
} FILE2;
#define FILE FILE2
static int FAILR = -1, FAILD = -1, STOP = -1, cancel, crew_lost, inlast = -1;
static unsigned slowr, slowd, slowm;
static void slp(unsigned us) { usleep(us ? rand() % us : 0); }
#define msleep(n) usleep(50)
static FILE *FIO_OpenFile(const char *p, int m)
{
    FILE *f = malloc(sizeof *f);
    const char *d = strstr(p, ".CR2");
    f->n = 100 - atoi(d - 4);
    return f;
}
/* last - back = 100-(count-1-n) */
static struct photo_job J;
static int FIO_SeekSkipFile(FILE *f, int at, int w) { return at; }
#define SEEK_SET 0
static int FIO_ReadFile(FILE *f, void *b, int n)
{
    int shot = J.count - 1 - f->n;
    slp(slowr);
    if (shot == FAILR)
        return 0;
    *(volatile unsigned *)b = shot + 1000;
    slp(slowr);
    return n;
}
static void FIO_CloseFile(FILE *f) { free(f); }
static struct
{
    int run;
    unsigned *in, *out, want;
    pthread_t t;
} C;
static void *dec(void *x)
{
    unsigned v = *(volatile unsigned *)C.in;
    *(volatile unsigned *)C.out = 0;
    slp(slowd);
    if (*(volatile unsigned *)C.in != v)
    {
        printf("INPUT HURT\n");
        exit(1);
    }
    *(volatile unsigned *)C.out = v;
    return 0;
}
static int chip_start(uint32_t a, uint32_t n, uint32_t o, unsigned w);
static uint8_t *MEM;
#define uint32_t_of(x) ((uint32_t)((uint8_t *)(x) - MEM))
static int chip_start(uint32_t a, uint32_t n, uint32_t o, unsigned w)
{
    if (C.run)
    {
        printf("TWO DECODES\n");
        exit(1);
    }
    C.in = (void *)(uintptr_t)a;
    C.out = (void *)(uintptr_t)o;
    C.run = 1;
    pthread_create(&C.t, 0, dec, 0);
    return 1;
}
static int nd;
static int chip_wait(void)
{
    if (!C.run)
    {
        printf("NO DECODE\n");
        exit(1);
    }
    pthread_join(C.t, 0);
    C.run = 0;
    return nd++ != FAILD;
}
static int room_whole(void *r) { return 1; }
static int photo_stopped(void) { return cancel; }
static void crew_cache_out(void) { __sync_synchronize(); }
#define NotifyBox(...)
static struct quick K;
static pthread_t T;
static int NOTASK;
static void *task(void *x)
{
    struct card_move *m = x;
    m->ok = m->then(m->context);
    __sync_synchronize();
    m->over = 1;
    return 0;
}
static int card_post(struct card_move *m)
{
    if (NOTASK)
        return 0;
    m->running = 1;
    m->over = 0;
    pthread_create(&T, 0, task, m);
    return 1;
}
static int card_wait(struct card_move *m)
{
    if (m->running)
    {
        pthread_join(T, 0);
        m->running = 0;
    }
    return m->ok;
}
#include "hdrplus_loader.h"
#include <sys/mman.h>
static int one(unsigned count, unsigned places, int two)
{
    memset(&K, 0, sizeof K);
    nd = 0;
    cancel = 0;
    C.run = 0;
    J.count = count;
    J.last = 100;
    J.dir = "A";
    J.prefix = "B";
    for (int i = 0; i < 64; i++)
        J.strip[i].bytes = 64;
    K.job = &J;
    K.q.count = count;
    K.q.places = places;
    for (int i = 0; i < 4; i++)
        K.shot[i] = MEM + 4096 * (i % places);
    K.input[0] = MEM + 65536;
    K.input[1] = two ? MEM + 69632 : K.input[0];
    K.fetch.ok = 1;
    K.loader = quick_begin(&K);
    slp(slowm);
    __sync_synchronize();
    K.placed = 1;
#define SEE(p, n)                                                              \
    do                                                                         \
    {                                                                          \
        if (*(volatile unsigned *)(p) != (n) + 1000)                           \
        {                                                                      \
            printf("SHOT %u HURT\n", n);                                       \
            exit(1);                                                           \
        }                                                                      \
    } while (0)
    int ok = 1;
    const uint32_t *ref, *a[2];
    if (!(ok = quick_decode(&K, 0)))
        goto out;
    ref = K.q.shot.at;
    SEE(ref, 0);
    for (unsigned k = 1; k < count;)
    {
        unsigned b = k,
                 end = places > 2 && k > 1 && k + 1 < count ? k + 2 : k + 1;
        for (; k < end; k++)
        {
            if ((int)k == STOP)
            {
                ok = 0;
                goto out;
            }
            if (!(ok = quick_decode(&K, k)))
                goto out;
            a[k - b] = K.q.shot.at;
            SEE(a[k - b], k);
        }
        slp(slowm);
        if (b == 1 && places > 1)
            SEE(ref, 0);
        for (unsigned i = b; i < k; i++)
            SEE(a[i - b], i);
    }
out:
    quick_close(&K);
    if (C.run)
    {
        printf("STILL DECODING\n");
        exit(1);
    }
    return ok;
}
int main(void)
{
    MEM = mmap((void *)0x10000000, 1 << 20, 3, MAP_PRIVATE | MAP_ANONYMOUS, -1,
               0);
    if (MEM == MAP_FAILED || (uintptr_t)MEM > UINT32_MAX - (1 << 20))
        return 1;
    int runs = 0;
    unsigned sp[3] = {0, 300, 1500};
    for (int s = 0; s < 27; s++)
    {
        slowr = sp[s % 3];
        slowd = sp[s / 3 % 3];
        slowm = sp[s / 9];
        for (unsigned c = 2; c <= 9; c++)
            for (int p = 1; p <= 4; p *= 2)
                for (int t = 0; t < 2; t++)
                    for (NOTASK = 0; NOTASK < 2; NOTASK++)
                    {
                        FAILR = FAILD = STOP = -1;
                        if (!one(c, p, t))
                        {
                            printf("FAILED %u %d %d\n", c, p, t);
                            return 1;
                        }
                        runs++;
                        if (c < 5)
                        {
                            int x = rand() % c;
                            FAILR = x;
                            if (one(c, p, t))
                            {
                                printf("READ\n");
                                return 1;
                            }
                            FAILR = -1;
                            FAILD = x;
                            if (one(c, p, t))
                            {
                                printf("DEC\n");
                                return 1;
                            }
                            FAILD = -1;
                            if (x)
                            {
                                runs++;
                                STOP = x;
                                if (one(c, p, t))
                                    return 1;
                            }
                            runs += 2;
                        }
                    }
    }
    printf("%d runs, LOADER OK\n", runs);
    return 0;
}
