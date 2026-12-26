/* host MODE START_MS LENGTH_MS CLIP OUT.DNG [FIRST_CLIP]    MODE as in merge.h. DIR, SLIT, AT, STOPS, HORIZON, SOFT from the environment */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <fcntl.h>
#include <time.h>
static int stop_after = -1, polls;
static int lx_stop(void) { return stop_after >= 0 && polls++ >= stop_after; }
static FILE *FIO_OpenFile(const char *n, int m) { (void)m; return fopen(n, "rb"); }
static FILE *FIO_CreateFile(const char *n) { return fopen(n, "wb"); }
static int FIO_ReadFile(FILE *f, void *p, unsigned n) { return fread(p, 1, n, f); }
static int budget = -1;
static int FIO_WriteFile(FILE *f, const void *p, unsigned n) { if (budget >= 0 && (budget -= n) < 0) return -1; return fwrite(p, 1, n, f); }
static void FIO_CloseFile(FILE *f) { fclose(f); }
static int64_t FIO_SeekSkipFile(FILE *f, int64_t at, int w) { return fseeko(f, at, w) ? -1 : ftello(f); }
static int FIO_GetFileSize(const char *n, uint32_t *s) { FILE *f = fopen(n, "rb"); if (!f) return -1; fseeko(f, 0, SEEK_END); *s = ftello(f); fclose(f); return 0; }
static void FIO_RemoveFile(const char *n) { remove(n); }
#include "../clip.h"
static long in_use, high;
static int denied = -1, allocations;
static void *take(unsigned n) { allocations++; if (denied >= 0 && !denied--) return NULL; size_t *p = malloc(n + 16); *p = n; in_use += n; if (in_use > high) high = in_use; return p + 2; }
static void drop(void *q) { size_t *p = (size_t *)q - 2; in_use -= *p; free(p); }
static int env(const char *n, int d) { return getenv(n) ? atoi(getenv(n)) : d; }
int main(int c, char **a)
{
    if (c < 6) return 2;
    if (getenv("STOP")) stop_after = atoi(getenv("STOP"));
    if (getenv("DENY")) denied = atoi(getenv("DENY"));
    if (getenv("FULL")) budget = atoi(getenv("FULL"));
    struct lx_job j = { .path = a[4], .out = a[5], .mode = atoi(a[1]), .start_ms = atoi(a[2]), .length_ms = atoi(a[3]),
        .dir = env("DIR", 0), .slit = env("SLIT", 0), .at = env("AT", 50), .stops = env("STOPS", 2), .horizon = env("HORIZON", 50), .soft = env("SOFT", 1) };
    static uint8_t io[LX_IO]; lx_io = io;
    clock_t t = clock();
    struct lx_job k = j; k.path = c > 6 ? a[6] : getenv("OTHER");
    const int two = j.mode == LX_DOUBLE;
    int ok = lx_read(&j, take, drop);
    if (ok && two && !(ok = lx_read(&k, take, drop))) j.error = k.error;
    ok = ok && lx_write(&j, two ? &k : NULL, env("BLEND", 0), take, drop);
    if (j.mode == LX_FLASH) printf("flashes %u, ", j.m.tile.found);
    printf("%s frames %u of %u-%u missing %u, %ux%u %u-bit, parts %u, iso %u shutter %u us, peak memory %ld KiB, %.0f ms per frame%s%s\n",
           ok ? "OK" : "REFUSED", j.m.frames, j.first, j.last, j.missing, j.photo.w, j.photo.h, j.m.bits, j.chunks, j.photo.iso, j.shutter_us,
           high >> 10, j.m.frames ? 1000. * (clock() - t) / CLOCKS_PER_SEC / j.m.frames : 0, j.error ? ", " : "", j.error ? j.error : "");
    lx_free(&j.m, drop); if (two) lx_free(&k.m, drop);
    if (in_use) { puts("LEAK"); return 3; }
    if (getenv("COUNT_ALLOC")) fprintf(stderr, "allocations %d\n", allocations);
    return !ok;
}
