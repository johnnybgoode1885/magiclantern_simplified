/* Exercise the complete series line with the formatter used by the 5D4. */
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../../../platform/5D4.133/unsigned-format.h"

static char line[2048];
static int camera_snprintf(char *out, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = ml_vsnprintf(out, size - 1, format, args);
    va_end(args);
    return n;
}

static FILE *FIO_CreateFileOrAppend(const char *path)
{
    assert(!strcmp(path, "ML/LOGS/NIGHT.LOG"));
    return stdout;
}

static void my_fprintf(FILE *file, const char *format, ...)
{
    assert(file == stdout);
    va_list args;
    va_start(args, format);
    ml_vsnprintf(line, sizeof(line) - 1, format, args);
    va_end(args);
}

static void FIO_WriteFile(FILE *file, const char *data, size_t n)
{
    size_t pos = strlen(line);
    assert(file == stdout && pos + n < sizeof(line));
    memcpy(line + pos, data, n);
    line[pos + n] = 0;
}

static void FIO_CloseFile(FILE *file) { assert(file == stdout); }
#define snprintf camera_snprintf
#include "../burst/hdrplus_night_log.h"

uint32_t night_step(unsigned i)
{
    return i == 0 ? ('c' << 24) : i == 1 ? ('f' << 24) | 5012 : 0;
}

int main(void)
{
    struct night_state state = {
        .name = "NSGT0001.MLV", .wanted = 3, .kept = 3, .files = 1,
        .iso_code = 0x5a, .bins = {1, 2, 3, 4, 5, 6}, .frame_ms = {0, 125, 4294967295u}
    };
    electronic_log(&state, 6000);
    const char expected[] =
        "NSGT0001.MLV wanted 3 kept 3 lost 0 bad 0 places 0 files 1 error 0 errno 0 reason 0 pinned 0"
        " iso 5a us 0 start_ms 0 span_ms 0 write_ms 0 longest_ms 0 all_ms 6000 steps c0 f5012"
        " pieces 1,2,3,4,5,6 piece_ms 0 piece_no 0 header_ms 0 create_ms 0 close_ms 0 align 0,0"
        " frames_ms 0,125,4294967295\n";
    if (strcmp(line, expected))
    {
        printf("Unexpected NIGHT.LOG line: %s", line);
        return 1;
    }
    char suffix[4];
    snprintf(suffix, sizeof(suffix), "M%02u", 0u);
    assert(!strcmp(suffix, "M00"));
    puts("5D4 NIGHT.LOG line and file suffix match");
    return 0;
}
