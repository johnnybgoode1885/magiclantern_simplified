/* 5D4 1.3.3 ROM vsnprintf emits "u" for %u and can desynchronize the
 * remaining arguments. Handle the complete mixed row in ML when it uses
 * unsigned decimal. Leave all other formats to the original formatter.
 * No allocation or shared scratch in display and recorder tasks. */
static int uses_unsigned_decimal(const char *s)
{
    while (*s)
    {
        if (*s++ != '%') continue;
        while (*s == '-' || *s == '+' || *s == ' ' || *s == '#' ||
               *s == '.' || *s == '*' || (*s >= '0' && *s <= '9')) s++;
        if (*s == 'u') return 1;
        if (*s) s++;
    }
    return 0;
}

int ml_vsnprintf(char *buf, size_t limit, const char *fmt, va_list ap)
{
    if (!uses_unsigned_decimal(fmt)) return vsnprintf(buf, limit, fmt, ap);
    size_t used = 0;
    while (*fmt && used < limit)
    {
        if (*fmt != '%')
        {
            buf[used++] = *fmt++;
            continue;
        }
        fmt++;
        if (*fmt == '%')
        {
            buf[used++] = *fmt++;
            continue;
        }
        int left = *fmt == '-';
        if (left) fmt++;
        int zero = !left && *fmt == '0';
        unsigned width = 0;
        while (*fmt >= '0' && *fmt <= '9')
        {
            if (width < 65536) width = width * 10 + (*fmt - '0');
            fmt++;
        }
        const char *text;
        char digits[11];
        unsigned n = 0;
        int negative = 0;
        if (*fmt == 's')
        {
            text = va_arg(ap, const char *);
            if (!text) text = "(null)";
            while (n < limit - used && text[n]) n++;
            zero = 0;
        }
        else if (*fmt == 'u' || *fmt == 'd' || *fmt == 'x')
        {
            unsigned v;
            if (*fmt == 'd')
            {
                int value = va_arg(ap, int);
                negative = value < 0;
                v = negative ? 0u - (unsigned)value : (unsigned)value;
            }
            else v = va_arg(ap, unsigned);
            unsigned base = *fmt == 'x' ? 16 : 10;
            do {
                digits[sizeof(digits)-1-n++] = "0123456789abcdef"[v % base];
                v /= base;
            } while (v);
            text = digits + sizeof(digits) - n;
        }
        else
        {
            /* Never guess the position of the next argument. */
            break;
        }
        fmt++;
        unsigned pad = width > n + negative ? width - n - negative : 0;
        if (!left && !zero)
            while (pad && used < limit) { buf[used++] = ' '; pad--; }
        if (negative && used < limit) buf[used++] = '-';
        if (zero)
            while (pad && used < limit) { buf[used++] = '0'; pad--; }
        for (unsigned i=0; i<n && used<limit; i++) buf[used++] = text[i];
        if (left)
            while (pad && used < limit) { buf[used++] = ' '; pad--; }
    }
    buf[used] = 0;
    return used;
}
