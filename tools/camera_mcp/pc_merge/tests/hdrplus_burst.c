/* Host run of the camera merge: hdrplus_burst out.DNG first.CR2 second.CR2 ...
 * or, for a silent series: hdrplus_burst out.DNG series.MLV [shots]
 * Also writes the finished picture to out.DNG.JPG. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include "../hdrplus_mlv.h"

static int read_at(void *file, uint32_t offset, void *out, unsigned bytes)
{
    return fseek(file, offset, SEEK_SET) == 0 && fread(out, 1, bytes, file) == bytes;
}

static int append(void *file, const void *data, unsigned bytes)
{
    return fseek(file, 0, SEEK_END) == 0 && fwrite(data, 1, bytes, file) == bytes;
}

static int write_jpeg(void *file, const void *data, unsigned bytes)
{
    return fwrite(data, 1, bytes, file) == bytes;
}

static int finish(struct hs_session *s, unsigned merged, const char *dng)
{
    static struct hf_look look;
    static struct hj_writer jpeg;
    static uint8_t buffer[HJ_BUFFER];
    char name[512];
    snprintf(name, sizeof(name), "%s.JPG", dng);
    const unsigned bytes = hf_work_bytes(s->burst.width, s->burst.height);
    void *work = malloc(bytes);
    FILE *file = fopen(name, "wb");
    jpeg.context = file;
    jpeg.write = write_jpeg;
    jpeg.out = buffer;
    int ok = work && file && hs_finish(s, merged, 1, &look, work, &jpeg);
    printf("finish: memory %u KiB, exposure +%d.%02d to +%d.%02d EV\n", bytes >> 10,
           look.base / 256, look.base % 256 * 100 / 256, look.lift / 256, look.lift % 256 * 100 / 256);
    if (file) ok &= !fclose(file);
    free(work);
    return ok;
}

/* Decoded shots take 63 MB each. They go beside the result, not to /tmp,
 * which is memory on many computers. Without a name nothing stays behind. */
static FILE *scratch_file(const char *out)
{
    char name[4096];
    const char *slash = strrchr(out, '/');
    snprintf(name, sizeof(name), "%.*sHDRPXXXXXX", slash ? (int)(slash - out) + 1 : 0, out);
    const int fd = mkstemp(name);
    if (fd < 0) return NULL;
    remove(name);
    return fdopen(fd, "wb+");
}

int main(int argc, char **argv)
{
    static struct hs_session s;
    static const struct hs_files files = {read_at, append};
    static struct hm_series series;
    const char *dot = argc > 2 ? strrchr(argv[2], '.') : NULL;
    const int silent = dot && !strcasecmp(dot, ".MLV");
    unsigned count = argc - 2;
    if (silent)
    {
        if (!hm_open(&series, argv[2]))
        {
            fprintf(stderr, "%s: not a silent series, or damaged\n", argv[2]);
            return 2;
        }
        count = argc > 3 && (unsigned)atoi(argv[3]) < series.frames ? (unsigned)atoi(argv[3]) : series.frames;
    }
    if (argc < 3 || count < 2)
        return 2;
    if (count > HB_MAX_FRAMES) count = HB_MAX_FRAMES;
    uint16_t *scratch = NULL, *thumbs = NULL;
    void *work = NULL;
    uint8_t header[HDRPLUS_DNG_DATA];
    int ok = 0;
    s.files = &files;
    FILE *out = fopen(argv[1], "wb+x");
    if (!out)
        return 2;
    s.output = out;
    for (unsigned f = 0; f < count; f++)
    {
        if (silent)
        {
            const struct cr2_bayer whole = { .width = series.width, .height = series.height, .last_slice = series.width };
            if (!f) s.io = malloc(hs_io_bytes(&whole));
            if (!s.io || !(s.frame[f].spill = scratch_file(argv[1])) || !hm_decode(&s, f, &series, f)) goto done;
            if (!f) printf("%u of %u frames, exposure %u us, %u bad pixels\n", count, series.frames,
                           (unsigned)((uint64_t)series.photo.shutter_num * 1000000 / series.photo.shutter_den), series.repaired);
            s.frame[f].window = malloc(s.burst.width * HS_WINDOW * 2);
            if (!s.frame[f].window) goto done;
            continue;
        }
        FILE *in = fopen(argv[2 + f], "rb");
        struct cr2_bayer image;
        if (!in || fseek(in, 0, SEEK_END))
            goto done;
        struct cr2_input input = {in, ftell(in), read_at};
        if (!cr2_open_bayer(&image, &input) || !(s.frame[f].spill = scratch_file(argv[1])))
            goto done;
        if (!f)
        {
            s.io = malloc(hs_io_bytes(&image));
            scratch = malloc(image.scan_width * 2);
        }
        if (!s.io || !scratch || !hs_decode(&s, f, &image, scratch))
        {
            fprintf(stderr, "%s: not part of this burst, or damaged\n", argv[2 + f]);
            goto done;
        }
        fclose(in);
        s.frame[f].window = malloc(s.burst.width * HS_WINDOW * 2);
        if (!s.frame[f].window)
            goto done;
    }
    thumbs = malloc(hb_thumb_bytes(&s.burst) * count);
    work = malloc(hb_work_bytes(&s.burst));
    if (!thumbs || !work)
        goto done;
    printf("black %u white %u read noise^2*16 %u photon noise %u memory %u MiB\n", s.burst.black, s.burst.white,
           s.burst.read_var, s.burst.shot_gain, (hb_work_bytes(&s.burst) + count * (hb_thumb_bytes(&s.burst) +
           s.burst.width * HS_WINDOW * 2)) >> 20);
    unsigned merged = hs_merge(&s, count, thumbs, work, 1, header);
    ok = merged && fseek(out, 0, SEEK_SET) == 0 && fwrite(header, sizeof(header), 1, out) == 1 &&
         finish(&s, merged, argv[1]);
    printf("reference %u, merged %u, coverage %u%%\n", s.burst.reference + 1, merged,
           s.burst.cells ? (unsigned)((uint64_t)s.burst.cells_merged * 100 / 256 / s.burst.cells) : 0);
    for (unsigned f = 0; f < count; f++)
        printf("  %u: shift %d %d, light %u, %s\n", f + 1, s.burst.frame[f].dx, s.burst.frame[f].dy,
               s.burst.frame[f].gain[1], f == s.burst.reference ? "reference" :
               s.burst.frame[f].used ? "used" : "left out");
done:
    hm_close(&series);
    free(scratch); free(thumbs); free(work); free(s.io);
    for (unsigned f = 0; f < count; f++)
    {
        free(s.frame[f].window);
        if (s.frame[f].spill) fclose(s.frame[f].spill);
    }
    fclose(out);
    if (!ok) remove(argv[1]);
    return !ok;
}
