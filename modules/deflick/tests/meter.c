/* Compare the deflicker's quick CR2 meter with a full decode of the RAW.
 * gcc -O2 -fsanitize=undefined -fsanitize-trap -o meter meter.c -lm && ./meter *.CR2
 * PASS needs every file within 0.06 EV and a cut-off copy rejected. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../cr2_meter.h"

static int rd(void *c, uint32_t o, void *d, unsigned n)
{ return !fseek(c, o, SEEK_SET) && fread(d, 1, n, c) == n; }

static uint32_t green[16384], total;
static int sink(void *c, unsigned x, unsigned y, const uint16_t *s, unsigned n)
{
    const struct cr2_photo *p = c;
    for (unsigned i = 0; i < n; i++)
        if (x + i >= p->x && y >= p->y && ((x + i + y) & 1) && ++total)
            green[s[i] & 16383]++;
    return 1;
}

int main(int argc, char **argv)
{
    static struct cr2_bayer work, full;
    static uint32_t histogram[CR2_METER_LEVELS];
    static uint8_t io[6 * 5461];
    static uint16_t row[20000];
    int failed = 0;
    double worst = 0;
    for (int k = 1; k < argc; k++)
    {
        FILE *f = fopen(argv[k], "rb");
        if (!f || fseek(f, 0, SEEK_END)) return 2;
        struct cr2_input in = {f, ftell(f), rd}, cut = in;
        struct cr2_meter m;
        struct cr2_photo photo;
        cut.size = 20000000;
        int rejected = !cr2_meter_green(&cut, &work, histogram, io, sizeof(io), 50, &m);
        memset(green, 0, sizeof(green)); total = 0;
        if (!cr2_meter_green(&in, &work, histogram, io, sizeof(io), 50, &m) ||
            !cr2_open_bayer(&full, &in) || !cr2_photo_info(&full, &photo) ||
            !cr2_decode_bayer(&full, row, 20000, sink, &photo))
        { printf("FAIL %s: not read\n", argv[k]); failed++; fclose(f); continue; }
        uint32_t seen = 0; int raw = 0;
        while ((seen += green[raw]) < total / 2) raw++;
        double ev = log2(fmax(m.level - m.black, 1) / fmax(raw - m.black, 1));
        /* below 16 levels above black there is no usable signal to compare */
        int dark = raw - m.black < 16, ok = rejected && (dark || fabs(ev) < 0.06);
        if (!dark && fabs(ev) > worst) worst = fabs(ev);
        printf("%s %s iso %u black %d raw %d meter %d %+.3f EV%s%s\n", ok ? "ok  " : "FAIL",
               strrchr(argv[k], '/') + 1, photo.iso, m.black, raw, m.level, ev,
               dark ? " (dark)" : "", rejected ? "" : " cut-off copy accepted");
        failed += !ok;
        fclose(f);
    }
    printf("%s: %d files, %d failed, worst %.3f EV\n", failed ? "FAIL" : "PASS", argc - 1, failed, worst);
    return !!failed;
}
