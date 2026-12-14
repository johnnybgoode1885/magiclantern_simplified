/* loglist: READ-ONLY. Lists *.LOG files in B:/, B:/ML/LOGS/, A:/ and returns
 * the contents (up to 6 KiB each) of files named CRASH*, ASSERT*, ERR*.
 * Rows: 'FILE' name(12 bytes) | size, then 'DATA' rows of 16 bytes per dumped file. */
#define CONFIG_5D4
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
#define MAXR 3000
static uint32_t rows[MAXR][4]; static unsigned nrow, cur; static int done;
static char buf[6144];
static void addrow(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{ if (nrow < MAXR) { rows[nrow][0] = a; rows[nrow][1] = b; rows[nrow][2] = c; rows[nrow][3] = d; nrow++; } }
static int pre(const char *s, const char *p) { while (*p) if (*s++ != *p++) return 0; return 1; }
static void scan(const char *dir)
{
    struct fio_file f;
    struct fio_dirent *d = FIO_FindFirstEx(dir, &f);
    if (IS_ERROR(d)) { addrow(0x4E4F4449, 0, 0, (uint32_t)dir[0]); return; }
    do {
        int n = strlen(f.name);
        if (n > 4 && !strcmp(f.name + n - 4, ".LOG"))
        {
            uint32_t w[3] = {0}; memcpy(w, f.name, n < 12 ? n : 12);
            addrow(0x454C4946 ^ (dir[0] == 'A'), w[0] | 0, w[1], f.size);  /* 'FILE' */
            rows[nrow-1][3] = f.size; rows[nrow-1][0] = w[2] ? w[2] : 0x454C4946;
            if (pre(f.name, "CRASH") || pre(f.name, "ASSERT") || pre(f.name, "ERR") || pre(f.name, "LLINE"))
            {
                char path[64]; snprintf(path, sizeof(path), "%s%s", dir, f.name);
                int r = read_file(path, buf, sizeof(buf));
                addrow(0x41544144, w[0], w[1], r);                     /* 'DATA' header */
                for (int i = 0; r > 0 && i < r; i += 16) addrow(((uint32_t *)(buf + i))[0], ((uint32_t *)(buf + i))[1], ((uint32_t *)(buf + i))[2], ((uint32_t *)(buf + i))[3]);
            }
        }
    } while (FIO_FindNextEx(d, &f) == 0);
    FIO_FindClose(d);
}
void rawprobe_run(uint32_t r[4])
{
    if (!done) { done = 1; scan("B:/"); scan("B:/ML/LOGS/"); scan("A:/"); addrow(0x444E45, nrow, 0, 0); }
    for (int i = 0; i < 4; i++) r[i] = cur < nrow ? rows[cur][i] : 0;
    cur++;
}
