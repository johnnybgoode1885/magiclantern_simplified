/* Merge every burst in a folder of 5D4 CR2s on the PC.
 *   cc -O2 -fopenmp hdrplus_burst.c -o hdrplus_burst
 *   cc -O2 hdrplus_folder.c -o hdrplus_folder
 *   ./hdrplus_folder PHOTO_FOLDER OUTPUT_FOLDER
 * A series shot with "Merge later on PC" has a list, HDR_number.TXT, that says
 * which photos belong together. For the rest, shots with equal settings taken
 * right after each other form a burst. A series taken with the electronic
 * shutter is one file, NSGTnumber.MLV. Up to 100 shots. Each burst
 * becomes HDR_name.DNG and HDR_name.DNG.JPG. The camera's files are only read, and
 * results that already exist are kept. */
#define _GNU_SOURCE
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../hdrplus_session.h"

static int read_at(void *file, uint32_t offset, void *out, unsigned bytes)
{
    return fseek(file, offset, SEEK_SET) == 0 && fread(out, 1, bytes, file) == bytes;
}

static int is_cr2(const struct dirent *entry)
{
    const size_t n = strlen(entry->d_name);
    return n > 4 && !strcasecmp(entry->d_name + n - 4, ".CR2");
}

static int is_silent(const struct dirent *entry)
{
    const size_t n = strlen(entry->d_name);
    return n > 8 && !strncasecmp(entry->d_name, "NSGT", 4) && !strcasecmp(entry->d_name + n - 4, ".MLV");
}

static int photo_info(const char *path, struct cr2_photo *photo)
{
    struct cr2_bayer image;
    FILE *in = fopen(path, "rb");
    int ok = in && fseek(in, 0, SEEK_END) == 0;
    if (ok)
    {
        struct cr2_input input = {in, ftell(in), read_at};
        ok = cr2_open_bayer(&image, &input) && cr2_photo_info(&image, photo);
    }
    if (in) fclose(in);
    return ok;
}

static int merge(const char *tool, const char *out, char **path, unsigned count, const char *first)
{
    char name[4096], *args[HB_MAX_FRAMES + 3];
    snprintf(name, sizeof(name), "%s/HDR_%.*s.DNG", out, (int)strlen(first) - 4, first);
    if (count > 1) printf("%s: %u shots\n", name, count);
    else printf("%s: silent series\n", name);
    fflush(stdout);
    if (access(name, F_OK) == 0)
    {
        puts("  already merged");
        return 1;
    }
    args[0] = (char *)tool;
    args[1] = name;
    for (unsigned i = 0; i < count; i++) args[2 + i] = path[i];
    args[2 + count] = NULL;
    const pid_t child = fork();
    if (!child)
    {
        execv(tool, args);
        _exit(127);
    }
    int status;
    if (child < 0 || waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status))
    {
        puts("  not merged");
        return 0;
    }
    return 1;
}

/* Photos named in a list from the camera, in order. Their entries in files
 * become NULL, so that they are not used twice. Returns 0 and leaves files as
 * it was if one is missing. */
static unsigned take_list(const char *folder, const char *name, struct dirent **files, int total, char **path, char first[256])
{
    char line[256], photo[64], list[4096];
    struct dirent *taken[HB_MAX_FRAMES];
    int at[HB_MAX_FRAMES];
    unsigned shots = 0, count = 0, right = 0;
    int when;
    snprintf(list, sizeof(list), "%s/%s", folder, name);
    FILE *in = fopen(list, "r");
    while (in && fgets(line, sizeof(line), in))
    {
        if (!strncmp(line, "HDRPLUS 1", 9)) right = 1;
        sscanf(line, "shots %u", &shots);
        if (!right || strncmp(line, "shot ", 5) || sscanf(line, "shot %63s %d", photo, &when) != 2 || count == HB_MAX_FRAMES) continue;
        int i = 0;
        while (i < total && (!files[i] || strcasecmp(files[i]->d_name, photo))) i++;
        if (i == total)
        {
            printf("%s: %s is not here\n", name, photo);
            break;
        }
        if (asprintf(&path[count], "%s/%s", folder, files[i]->d_name) < 0) exit(2);
        if (!count) snprintf(first, 256, "%s", files[i]->d_name);
        taken[count] = files[i];
        at[count++] = i;
        files[i] = NULL;
    }
    if (in) fclose(in);
    if (count == shots && count > 1)
    {
        for (unsigned i = 0; i < count; i++) free(taken[i]);
        return count;
    }
    if (right) printf("%s: skipped, %u of %u shots found\n", name, count, shots);
    while (count)
    {
        free(path[--count]);
        files[at[count]] = taken[count];
    }
    return 0;
}

static int is_list(const struct dirent *entry)
{
    const size_t n = strlen(entry->d_name);
    return n > 8 && !strncasecmp(entry->d_name, "HDR_", 4) && !strcasecmp(entry->d_name + n - 4, ".TXT");
}

int main(int argc, char **argv)
{
    struct dirent **files;
    char tool[4096], *path[HB_MAX_FRAMES];
    if (argc != 3)
    {
        fputs("usage: hdrplus_folder PHOTO_FOLDER OUTPUT_FOLDER\n", stderr);
        return 2;
    }
    const char *slash = strrchr(argv[0], '/');
    snprintf(tool, sizeof(tool), "%.*shdrplus_burst", slash ? (int)(slash - argv[0]) + 1 : 2, slash ? argv[0] : "./");
    const int total = scandir(argv[1], &files, is_cr2, alphasort);
    if (total < 0 || access(tool, X_OK) || access(argv[2], W_OK))
    {
        fprintf(stderr, "cannot open %s\n", total < 0 ? argv[1] : access(tool, X_OK) ? tool : argv[2]);
        return 2;
    }
    struct cr2_photo last = {0};
    unsigned count = 0, bursts = 0, failed = 0, single = 0;
    struct dirent **lists;
    const int listed = scandir(argv[1], &lists, is_list, alphasort);
    for (int i = 0; i < listed; i++)
    {
        char name[256];
        if ((count = take_list(argv[1], lists[i]->d_name, files, total, path, name)))
        {
            bursts++;
            failed += !merge(tool, argv[2], path, count, name);
        }
        while (count) free(path[--count]);
        free(lists[i]);
    }
    if (listed >= 0) free(lists);
    struct dirent **series;
    const int silent = scandir(argv[1], &series, is_silent, alphasort);
    for (int i = 0; i < silent; i++)
    {
        char *file;
        if (asprintf(&file, "%s/%s", argv[1], series[i]->d_name) < 0) return 2;
        bursts++;
        failed += !merge(tool, argv[2], &file, 1, series[i]->d_name);
        free(file);
        free(series[i]);
    }
    if (silent >= 0) free(series);
    const char *first = NULL;
    for (int i = 0; i <= total; i++)
    {
        struct cr2_photo now = {0};
        char *next = NULL;
        int ok = 0;
        if (i < total && !files[i]) continue;
        if (i < total)
        {
            if (asprintf(&next, "%s/%s", argv[1], files[i]->d_name) < 0) return 2;
            ok = photo_info(next, &now);
            if (!ok) printf("%s: skipped, not a readable full-size 5D4 RAW\n", next);
        }
        if (count && (!ok || count == HB_MAX_FRAMES || !hs_same_burst(&last, &now)))
        {
            if (count > 1)
            {
                bursts++;
                failed += !merge(tool, argv[2], path, count, first);
            }
            else
                single++;
            while (count) free(path[--count]);
        }
        if (ok)
        {
            if (!count) first = files[i]->d_name;
            path[count++] = next;
            last = now;
        }
        else
            free(next);
    }
    printf("%u bursts, %u failed, %u single shots\n", bursts, failed, single);
    while (count) free(path[--count]);
    for (int i = 0; i < total; i++) free(files[i]);
    free(files);
    return failed != 0;
}
