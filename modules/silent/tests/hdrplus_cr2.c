#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../hdrplus_cr2_dng.h"

static int read_file_at(void *context, uint32_t offset, void *data, unsigned count)
{
    FILE *file = context;
    return fseek(file, offset, SEEK_SET) == 0 && fread(data, 1, count, file) == count;
}

static int write_file_at(void *context, uint32_t offset, const void *data, unsigned count)
{
    FILE *file = context;
    return fseek(file, offset, SEEK_SET) == 0 && fwrite(data, 1, count, file) == count;
}

static int open_image(FILE *file, struct cr2_bayer *image)
{
    if (!file || fseek(file, 0, SEEK_END))
        return 0;
    long bytes = ftell(file);
    if (bytes < 16 || (unsigned long)bytes > UINT32_MAX)
        return 0;
    struct cr2_input input = {file, bytes, read_file_at};
    return cr2_open_bayer(image, &input);
}

struct raw_output
{
    FILE *file;
    unsigned width;
};

static int raw_span(void *context, unsigned x, unsigned y,
                    const uint16_t *row, unsigned count)
{
    struct raw_output *out = context;
    return write_file_at(out->file, (y * out->width + x) * 2, row, count * 2);
}

int main(int argc, char **argv)
{
    if (argc != 3 && argc != 4)
        return 2;
    struct cr2_bayer a, b;
    FILE *first = fopen(argv[1], "rb"), *second = NULL;
    FILE *out = NULL;
    uint16_t *scratch = NULL;
    int ok = 0;
    if (!open_image(first, &a))
        goto done;
    struct cr2_photo photo;
    if (!cr2_photo_info(&a, &photo))
        goto done;
    printf("Sensor %ux%u active %ux%u+%u+%u, model %08x\n",
           a.width, a.height, photo.width, photo.height, photo.x, photo.y, photo.model);
    out = fopen(argv[argc - 1], "wb");
    if (!out)
        goto done;
    if (argc == 3)
    {
        struct raw_output sink = {out, a.width};
        scratch = malloc(a.scan_width * sizeof(*scratch));
        if (scratch)
            ok = cr2_decode_bayer(&a, scratch, a.scan_width, raw_span, &sink);
    }
    else
    {
        second = fopen(argv[2], "rb");
        if (!open_image(second, &b))
            goto done;
        unsigned slice = a.slice_width > a.last_slice ? a.slice_width : a.last_slice;
        unsigned capacity = a.scan_width + b.scan_width + 4 * slice;
        scratch = malloc((capacity + photo.width) * sizeof(*scratch));
        if (!scratch)
            goto done;
        printf("Pair scratch including output span: %zu bytes\n",
               sizeof(a) + sizeof(b) + (capacity + photo.width) * sizeof(*scratch));
        struct cr2_dng dng = {out, write_file_at, photo, scratch + capacity, photo.width};
        ok = cr2_dng_header(&dng, 2048, 16383) &&
             cr2_merge_pair(&a, &b, scratch, capacity, 16383, 96, cr2_dng_span, &dng);
    }
done:
    free(scratch);
    if (first) fclose(first);
    if (second) fclose(second);
    if (out && fclose(out)) ok = 0;
    if (out && !ok) remove(argv[argc - 1]);
    return !ok;
}
