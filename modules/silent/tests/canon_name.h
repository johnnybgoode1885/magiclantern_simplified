#pragma once
/* Simulate the 8.3 names accepted by the camera: drive, then parts of 1 to 8
 * characters with at most one dot and 1 to 3 characters behind it. Everything else fails with errno 16. Every test's FIO_CreateFile asks here. */
#include <string.h>
static int canon_name(const char *path)
{
    if (path[0] && path[1] == ':')
    {
        if (!strchr("ABC", path[0]) || path[2] != '/') return 0;
        path += 3;
    }
    for (;;)
    {
        const size_t part = strcspn(path, "/"), base = strcspn(path, "./");
        if (!base || base > 8) return 0;
        if (base < part && (part - base - 1 < 1 || part - base - 1 > 3 || memchr(path + base + 1, '.', part - base - 1))) return 0;
        if (!path[part]) return 1;
        path += part + 1;
    }
}
