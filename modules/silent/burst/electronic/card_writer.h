/* The sensor fills a slot, then the card task writes it and returns it to the queue. */
#include "night_api.h"
extern int is_file(const char *path);
extern int task_create_optional(const char *, uint32_t, uint32_t, void (*)(void *), void *);

enum
{
    NPART = 0x800000,
    NAGE = FRAME_US + 25000,
    NPERFILE = 78 /* 4,272,876,544 bytes, below 4 GiB */,
    NBADMOST = 12,
    NLINE_NS = LCLK * 1000000u / KHZ
};
enum
{
    RMARK = 0x5a17f4ee,
    RSIDE = 11940,
    RTOP = CTOP,
    NLAST = CTOP + 4472 - 1
}; /* marks in the filler columns of the first and the last picture row */
static struct night_state ns;
static volatile uint32_t nstop, ncancel, nwriter, nbad,
    nbytes; /* finish, at once, the writer runs, its error, bytes on the card */
static uint32_t nbegan, nfirst, nlastat, ninfile;
static FILE *nfile;
static uint8_t nhead[CHEAD] __attribute__((aligned(64)));
static void rmark(uint32_t a)
{
    W32(a + RTOP * pitch + RSIDE) = RMARK;
    W32(a + NLAST * pitch + RSIDE) = RMARK;
}
static unsigned rmarks(uint32_t a)
{
    return (PIXEL(a + RTOP * pitch + RSIDE) == RMARK) + (PIXEL(a + NLAST * pitch + RSIDE) == RMARK);
}
static void rfree(unsigned n)
{
    uint32_t v = rq[n % RQ][2];
    rmark(rq[n % RQ][0]);
    WIDE_SYNC();
    rbusy[v >> 8][v & 255] = 0;
    WIDE_SYNC();
}
/* NSGT0001.MLV, then .M00, .M01 with a head of their own. Never over a file that is there. */
static void night_name(char *name, unsigned size, unsigned file)
{
    snprintf(name, size, "%s", ns.name);
    if (file)
        snprintf(name + strlen(name) - 3, 4, "M%02u", (file - 1) % 100);
}
static int night_failed(void)
{
    if (!ns.card_errno)
        ns.card_errno = night_errno();
    return 0;
}
static int night_header(int append)
{
    if (append)
        ns.bytes += CHEAD;
    uint32_t t = us();
    int ok = FIO_WriteFile(nfile, nhead, CHEAD) == CHEAD;
    t = (us() - t) / 1000;
    if (t > ns.header_ms)
        ns.header_ms = t;
    return ok;
}
static void night_shut(void)
{
    uint32_t t = us();
    FIO_CloseFile(nfile);
    nfile = 0;
    ns.close_ms += (us() - t) / 1000;
}
static int night_open(void)
{
    char name[64];
    night_name(name, sizeof(name), nfiles);
    clip_n = ninfile = 0;
    clip_header(nhead);
    if (is_file(name))
        return 0;
    uint32_t t = us();
    nfile = FIO_CreateFile(name);
    ns.create_ms += (us() - t) / 1000;
    if (!nfile)
        return night_failed();
    if (night_header(1))
        return 1;
    night_failed();
    night_shut();
    FIO_RemoveFile(name);
    return 0;
}
static void night_close(void)
{
    if (!nfile)
        return;
    clip_n = ninfile;
    clip_header(nhead); /* the number of whole frames goes in last */
    if (ninfile && (FIO_SeekSkipFile(nfile, 0, SEEK_SET) != 0 || !night_header(0)) && !nbad)
    {
        nbad = 54;
        night_failed();
    }
    night_shut();
    if (ninfile)
        nfiles++;
    else
    {
        char name[64];
        night_name(name, sizeof(name), nfiles);
        FIO_RemoveFile(name);
    }
}
/* The button, the menu, Live View and the screen. Only the task of the series calls it, also while it waits.
 */
static void night_poll(void)
{
    int a = night_asked();
    if (a == 1)
        nstop = 1;
    if (a > 1)
        ncancel = 1;
    if (!lv || lv_paused)
    {
        if (!ns.reason)
            ns.reason = 3;
        ncancel = 1;
    }
    if (ncancel && !ns.reason)
        ns.reason = 4;
    if (nstop && !ns.reason && rgranted < nlimit)
        ns.reason = 1;
    if ((nstop || ncancel || nbad) && clip_on)
    {
        clip_on = 0;
        WIDE_SYNC();
    }
    nshow = ns.kept << 16 | ns.wanted;
    cover_check();
}
static int night_write(unsigned n)
{
    const uint32_t *q = rq[n % RQ];
    uint32_t a = q[0], left = (pitch * rows + 511) & ~511u, t = us(), dt;
    if (ninfile == NPERFILE)
    {
        night_close();
        if (nbad || !night_open())
            return 0;
    }
    if (!ns.kept)
        nfirst = q[1];
    dt = q[1] - nfirst;
    mlv_vidf_hdr_t h = {.blockType = T4("VIDF"),
                        .blockSize = CHEAD + left,
                        .timestamp = 1000 + dt,
                        .frameNumber = ns.kept,
                        .frameSpace = CHEAD - sizeof(mlv_vidf_hdr_t)};
    uint32_t x[8] = {0x5447534e /* NSGT */,
                     1,
                     (dt + FRAME_US / 2) / FRAME_US,
                     q[3],
                     NLINE_NS,
                     (q[3] >> 16) * (NLINE_NS / 10) / 100,
                     0,
                     0};
    memset(nhead, 0, CHEAD);
    memcpy(nhead, &h, sizeof(h));
    memcpy(nhead + sizeof(h), x, sizeof(x));
    if (!night_header(1))
        return night_failed();
    for (uint32_t at = 0; at < left;)
    {
        uint32_t k = left - at > NPART ? NPART : left - at;
        ns.bytes += k;
        uint32_t w = us();
        int done = FIO_WriteFile(nfile, CPTR(a + at), k);
        w = (us() - w) / 1000;
        ns.bins[w < 150 ? 0 : w < 300 ? 1 : w < 600 ? 2 : w < 1200 ? 3 : w < 2400 ? 4 : 5]++;
        ns.pieces++;
        if (!ns.piece_no || w > ns.piece_ms)
        {
            ns.piece_ms = w;
            ns.piece_no = ns.pieces;
        }
        if (done != (int)k)
            return night_failed();
        at += k;
        nbytes += k;
        if (ncancel && at < left)
            return 0;
    }
    ns.kept++;
    ninfile++;
    nlastat = dt;
    t = (us() - t) / 1000;
    ns.write_ms += t;
    if (t > ns.longest_ms)
        ns.longest_ms = t;
    if (ns.kept <= 24)
        ns.frame_ms[ns.kept - 1] = t;
    return 1;
}
/* The writer: the oldest frame that is whole goes to the card, then its place is free. */
static void night_writer(void *arg)
{
    (void)arg;
    for (unsigned n = 0;; n++)
    {
        uint32_t w = us(), a;
        while (rgranted <= n || us() - rq[n % RQ][1] < NAGE)
        {
            if (ncancel || (rgranted <= n && (!clip_on || n >= nlimit)))
                goto done;
            if (us() - w > 2000000)
            {
                ns.reason = 2;
                goto done;
            } /* Canon asks for no frames any more */
            msleep(5);
        }
        a = rq[n % RQ][0];
        while (rmarks(a) && us() - rq[n % RQ][1] < 3 * FRAME_US)
            msleep(5);
        if (W32(a + pitch * rows) != RMARK)
        {
            nbad = 53;
            goto done;
        } /* written past its end */
        if (rmarks(a))
        { /* it never came, or not to its last row: another one instead */
            if (++ns.bad > NBADMOST)
            {
                ns.reason = 5;
                nbad = 53;
                goto done;
            }
            nlimit++;
            WIDE_SYNC();
            rfree(n);
            continue;
        }
        if (!night_write(n))
        {
            if (!ncancel)
                nbad = 54;
            goto done;
        }
        rfree(n);
    }
done:
    clip_on = 0;
    WIDE_SYNC();
    night_close();
    WIDE_SYNC();
    nwriter = 0;
}
static unsigned night(void)
{
    unsigned hung = 0;
    if (!(suite = shoot_malloc_suite(0)))
        return 52;
    find_room();
    {
        unsigned m = cnum[0] < cnum[1] ? cnum[0] : cnum[1];
        cnum[0] = cnum[1] = m;
    } /* as many below the middle as above */
    if (!cnum[0])
        return 52;
    nstep('m');
    ns.places = 2 * cnum[0];
    for (unsigned h = 0; h < 2; h++)
        for (unsigned k = 0; k < cnum[h]; k++)
        {
            uint32_t a = cfr[h][k], align = a & -a;
            if (!ns.align_min || align < ns.align_min)
                ns.align_min = align;
            if (align > ns.align_max)
                ns.align_max = align;
            rmark(a);
            W32(a + pitch * rows) = RMARK;
            rbusy[h][k] = 0;
        }
    cnext[0] = cnext[1] = ccount = 0;
    rgranted = rdropped = rwhen = 0;
    lstamps = 0;
    cphis = cmeas = 0;
    nguid = us();
    nfiles = 0;
    ns.iso_code = W32(EXPOSURE) & 0xffff;
    ns.exposure_us = nlens_us = (W32(EXPOSURE) >> 16) * (NLINE_NS / 10) / 100;
    if (!night_open())
    {
        headers_back();
        return 54;
    } /* the mark after a place may lie on a heap header */
    nstep('o');
    /* Move both sync timers to the end of the longer frame six frames before capture. */
    chead = 1;
    WIDE_SYNC();
    for (uint32_t w = us(); chead && us() - w < 500000;)
        msleep(5);
    if (!cheads)
    {
        chead = 0;
        night_close();
        headers_back();
        return 39;
    }
    for (uint32_t w = us(); us() - w < 6 * FRAME_US;)
    {
        night_poll();
        msleep(10);
    }
    ns.start_ms = (us() - nbegan) / 1000;
    nstep('f');
    nlimit = ns.wanted;
    nwriter = 1;
    clip_on = !nstop && !ncancel;
    WIDE_SYNC();
    if (!task_create_optional("night_card", 0x1a, 0x2000, night_writer, 0))
    {
        clip_on = 0;
        nwriter = 0;
        WIDE_SYNC();
        night_close();
        nbad = 68;
    }
    for (uint32_t w = us(), seen = 0; nwriter; msleep(5))
    {
        night_poll();
        if (seen != nbytes + ns.bad)
        {
            seen = nbytes + ns.bad;
            w = us();
        }
        if (us() - w > 30000000)
        {
            hung = 1;
            break;
        } /* a write hangs: photo memory and file stay with it */
    }
    clip_on = 0;
    WIDE_SYNC();
    ns.lost = rdropped;
    ns.span_ms = nlastat / 1000;
    ns.files = nfiles;
    night_poll(); /* the last count */
    nstep('e');
    times_back();
    /* Every request skips now. The sensor's writer must rest for 150 ms before anything else. */
    uint32_t rest = us(), in = 0;
    for (uint32_t w = us(); us() - w < 1500000;)
    {
        if (READ(0xd0026400))
            rest = us();
        if (us() - rest > 150000)
        {
            in = 1;
            break;
        }
        msleep(5);
    }
    if (hung)
    {
        ncancel = 1;
        pinned = 1;
        return 65;
    } /* should the write come back, the writer closes the file and ends */
    headers_back();
    if (wleak)
    {
        pinned = 1;
        return 63;
    }
    if (!in)
    {
        pinned = 1;
        return 50;
    }
    for (unsigned h = 0; h < 2; h++)
        for (unsigned k = 0; k < cnum[h]; k++)
            if (W32(cfr[h][k] + pitch * rows) != RMARK)
                nbad = 53;
    return nbad ? nbad : !ns.kept ? 64 : 0;
}
