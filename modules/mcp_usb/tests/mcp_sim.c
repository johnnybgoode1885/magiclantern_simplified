#include "../mcp.h"
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

extern void plat_delay_ms(int ms);

static int64_t monotonic_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

extern void plat_host_reset_fs(void);

static int read_full(void *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        size_t r = fread((char *)buf + got, 1, n - got, stdin);
        if (r == 0) return -1;
        got += r;
    }
    return 0;
}

static int write_full(const void *buf, size_t n)
{
    return fwrite(buf, 1, n, stdout) == n ? 0 : -1;
}

int main(void)
{
    mcp_init();
    plat_host_reset_fs();
    for (;;) {
        uint32_t hdr[7];
        uint8_t in[65536];
        uint8_t out[70000];
        uint32_t out_len = 0, rc = 0;
        uint32_t in_len;
        int64_t start = monotonic_ms();
        if (read_full(hdr, sizeof(hdr)) < 0) break;
        in_len = hdr[6];
        if (in_len > sizeof(in)) break;
        if (in_len && read_full(in, in_len) < 0) break;
        /* Account for the operator's idle time between packets. Otherwise
         * the virtual clock can rate-limit even a very slow GUI session. */
        int64_t idle = monotonic_ms() - start;
        if (idle > 0) plat_delay_ms(idle > 60000 ? 60000 : (int)idle);
        mcp_wire(hdr[0], hdr[1], hdr[2], hdr[3], hdr[4], in, in_len, out, sizeof(out), &out_len, &rc);
        mcp_worker_poll();
        {
            uint32_t rh[2] = { rc, out_len };
            if (write_full(rh, sizeof(rh)) < 0) break;
            if (out_len && write_full(out, out_len) < 0) break;
            fflush(stdout);
        }
        (void)hdr[5];
    }
    mcp_shutdown();
    return 0;
}
