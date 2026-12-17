#pragma once

/* Same limit as Canon vsnprintf: number of payload bytes, excluding NUL. */
#ifdef CONFIG_5D4_133
int ml_vsnprintf(char *buf, size_t limit, const char *fmt, va_list ap);
#else
#define ml_vsnprintf vsnprintf
#endif
