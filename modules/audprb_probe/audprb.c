/* 5D4.133 audprb: record ~2 s of camera audio through Canon's "music" ADC path (AudioMusic.c), RAM only.
 * Static trace (LOGS/ROM1.BIN): FE27493C(mode) sets music mode (A5A4+1C = mode, audio device mode 0xD/0xE);
 * FE274232(param) starts the ADC stream (needs A5A4+1C == 1); param = {?, StreamAdr, StreamSize, Sampling, Bitrate,
 * Channel, pRecCBR, pStopCBR, pvUserInstance}; StreamAdr 0 -> Canon's own stream buffer (FE370698/FE3706C8).
 * pRecCBR(r0, obj): new data at obj+D4 {adr1, size1, adr2, size2} (Canon's FE2748A4 writes these to its WAV).
 * FE27412A() stops (StopASIFDMAADC, then music mode 2). Writes ML/LOGS/AUDPRB.WAV (the only card write).
 * Rows: 0 {status, mode ret, start ret}, 1 {cb calls, bytes, stop cb seen}, 2 {adr1, size1, size2 of first cb},
 * 3 {first cb ms, last cb ms, min interval us}, 4 {max interval us, channels, rate}, 5 {peak, mean abs, (min+32768)<<16|(max+32768)},
 * 6 {samples, zero samples, wav saved}, 7..15 sample words from 1 s in. */
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define ROW_TAG 0x41550000
#define ROWS 16
#define W(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define RATE 48000
#define CH 1                       /* Canon's own music recorder (FE274A1C) uses 48000/16/1; FE274232 asserts if the ASIF start fails */
#define SECS 2
#define BUFSZ (RATE * CH * 2 * SECS)

static uint32_t page[ROWS][3];
static unsigned int next_row;
static int done;
static uint8_t *buf;
static volatile uint32_t nbytes, ncb, stop_seen, first_ms, last_ms, last_us, min_iv = 0xffffffff, max_iv, a1, s1, s2;
static uint32_t param[9];

static void put(const volatile uint8_t *src, uint32_t n)
{
    if (!src || !n) return;
    if (n > BUFSZ - nbytes) n = BUFSZ - nbytes;
    const volatile uint8_t *s = (const volatile uint8_t *)((uint32_t)src | 0x40000000);   /* DMA data: uncached */
    for (uint32_t i = 0; i < n; i++) buf[nbytes + i] = s[i];
    nbytes += n;
}
static void rec_cb(uint32_t r0, uint32_t obj)
{
    uint32_t now = get_us_clock();
    uint32_t ad1 = W(obj + 0xd4), sz1 = W(obj + 0xd8), ad2 = W(obj + 0xdc), sz2 = W(obj + 0xe0);
    if (!ncb) { a1 = ad1; s1 = sz1; s2 = sz2; first_ms = get_ms_clock(); }
    else { uint32_t iv = now - last_us; if (iv < min_iv) min_iv = iv; if (iv > max_iv) max_iv = iv; }
    last_us = now; last_ms = get_ms_clock();
    ncb++;
    if (sz1 < 0x100000) put((const volatile uint8_t *)ad1, sz1);
    if (sz2 && sz2 < 0x100000) put((const volatile uint8_t *)ad2, sz2);
}
static void stop_cb(uint32_t r0, uint32_t r1) { stop_seen++; }

static int save_wav(void)
{
    FILE *f = FIO_CreateFile("ML/LOGS/AUDPRB.WAV");
    if (!f) return 0;
    uint32_t h[11] = { 0x46464952, 36 + nbytes, 0x45564157, 0x20746d66, 16, 1 | (CH << 16), RATE,
                       RATE * CH * 2, (CH * 2) | (16 << 16), 0x61746164, nbytes };
    int ok = FIO_WriteFile(f, h, sizeof(h)) == sizeof(h) && FIO_WriteFile(f, buf, nbytes) == (int)nbytes;
    FIO_CloseFile(f);
    return ok;
}

static void capture(void)
{
    memset(page, 0, sizeof(page));
    if (!(lv && is_movie_mode() && RECORDING_STATE == 0)) { page[0][0] = 0xe1; return; }
    if (!buf) buf = malloc(BUFSZ);
    if (!buf) { page[0][0] = 0xe2; return; }
    int (*music_mode)(int) = (void *)0xfe27493d;
    int (*stream_start)(uint32_t *) = (void *)0xfe274233;
    int (*stream_stop)(void) = (void *)0xfe27412b;
    nbytes = ncb = stop_seen = max_iv = 0; min_iv = 0xffffffff;
    int mr = music_mode(1);
    page[0][1] = mr;
    if (mr || W(0xa5a4 + 0x1c) != 1) { page[0][0] = 0xe3; page[0][2] = W(0xa5a4 + 0x1c); music_mode(2); return; }
    memset(param, 0, sizeof(param));
    param[3] = RATE; param[4] = 16; param[5] = CH;
    param[6] = (uint32_t)rec_cb; param[7] = (uint32_t)stop_cb; param[8] = 0;
    int sr = stream_start(param);
    page[0][2] = sr;
    uint32_t t0 = get_ms_clock();
    while ((uint32_t)get_ms_clock() - t0 < SECS * 1000 + 300 && nbytes < BUFSZ) msleep(10);
    stream_stop();
    t0 = get_ms_clock();
    while (!stop_seen && (uint32_t)get_ms_clock() - t0 < 1000) msleep(10);
    msleep(50);
    page[0][0] = 2;
    page[1][0] = ncb; page[1][1] = nbytes; page[1][2] = stop_seen;
    page[2][0] = a1; page[2][1] = s1; page[2][2] = s2;
    page[3][0] = ncb ? first_ms - t0 + 0 : 0; page[3][1] = last_ms - first_ms; page[3][2] = min_iv;
    page[4][0] = max_iv; page[4][1] = W(0xa5a4 + 0x1c); page[4][2] = param[4] | param[5] << 8;
    int16_t *s = (int16_t *)buf; uint32_t n = nbytes / 2, pk = 0, zs = 0, ma = 0, mn = 0xffff, mx = 0;
    for (uint32_t i = 0; i < n; i++)
    {
        int v = s[i], a = v < 0 ? -v : v;
        if ((uint32_t)a > pk) pk = a;
        ma += a;
        if (!v) zs++;
        if ((uint32_t)(v + 32768) < mn) mn = v + 32768;
        if ((uint32_t)(v + 32768) > mx) mx = v + 32768;
    }
    page[5][0] = pk; page[5][1] = n ? ma / n : 0; page[5][2] = mn << 16 | mx;
    page[6][0] = n; page[6][1] = zs; page[6][2] = nbytes ? save_wav() : 0;
    uint32_t *w = (uint32_t *)buf + (nbytes > RATE * CH * 2 ? RATE * CH / 2 : 0);
    for (int r = 7; r < ROWS; r++)
        for (int c = 0; c < 3; c++)
            page[r][c] = nbytes >= 2 * RATE * CH + 4 * 30 ? w[(r - 7) * 3 + c] : 0;
}
void rawprobe_run(uint32_t result[4])
{
    if (!next_row && !done) { capture(); done = 1; }
    result[0] = ROW_TAG | next_row;
    memcpy(result + 1, page[next_row], sizeof(page[next_row]));
    if (++next_row == ROWS) next_row = 0;
}
