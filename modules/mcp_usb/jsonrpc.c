#include "mcp_priv.h"

void mcp_out_init(mcp_out *o, char *buf, int cap)
{
    o->buf = buf;
    o->cap = cap;
    o->len = 0;
    o->err = 0;
    if (cap > 0) buf[0] = 0;
}

void mcp_putc(mcp_out *o, char c)
{
    if (o->err) return;
    if (o->len + 1 >= o->cap) { o->err = 1; return; }
    o->buf[o->len++] = c;
    o->buf[o->len] = 0;
}

void mcp_puts(mcp_out *o, const char *s)
{
    if (!s) s = "";
    while (*s) mcp_putc(o, *s++);
}

void mcp_putn(mcp_out *o, const char *s, int n)
{
    int i;
    for (i = 0; i < n; i++) mcp_putc(o, s[i]);
}

/* Append one JSON string to an open array only if RESERVE bytes still fit
 * afterwards; otherwise leave the output as it was and return -1. */
int mcp_put_list_item(mcp_out *o, int index, const char *s, int reserve)
{
    int mark = o->len;
    if (o->err) return -1;
    if (index) mcp_putc(o, ',');
    mcp_put_json_str(o, s);
    if (o->err || o->cap - o->len - 1 < reserve) {
        o->len = mark;
        o->err = 0;
        if (o->cap > 0) o->buf[mark] = 0;
        return -1;
    }
    return 0;
}

void mcp_put_u32(mcp_out *o, uint32_t v)
{
    char tmp[12];
    int n = 0;
    if (v == 0) { mcp_putc(o, '0'); return; }
    while (v && n < 11) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n--) mcp_putc(o, tmp[n]);
}

void mcp_put_i32(mcp_out *o, int32_t v)
{
    if (v < 0) {
        mcp_putc(o, '-');
        mcp_put_u32(o, (uint32_t)(-(v + 1)) + 1u);
    } else mcp_put_u32(o, (uint32_t)v);
}

void mcp_put_u64s(mcp_out *o, uint64_t v)
{
    char tmp[24];
    int n = 0;
    mcp_putc(o, '"');
    if (v == 0) tmp[n++] = '0';
    while (v && n < 23) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n--) mcp_putc(o, tmp[n]);
    mcp_putc(o, '"');
}

void mcp_put_job_id(mcp_out *o, const char *job)
{
    if (!job || !job[0]) mcp_puts(o, "null");
    else mcp_put_json_str(o, job);
}

/* Length of one valid UTF-8 sequence at s, or 0 if the next bytes are not valid UTF-8. */
static int utf8_seq(const char *s)
{
    unsigned char c = (unsigned char)s[0];
    int need, j;
    if (c < 0x80) return 1;
    if ((c & 0xe0) == 0xc0) need = 1;
    else if ((c & 0xf0) == 0xe0) need = 2;
    else if ((c & 0xf8) == 0xf0) need = 3;
    else return 0;
    if (need == 1 && c < 0xc2) return 0;
    for (j = 1; j <= need; j++) {
        unsigned char d = (unsigned char)s[j];
        if (!d || (d & 0xc0) != 0x80) return 0;
    }
    if (need == 2) {
        unsigned char d = (unsigned char)s[1];
        if (c == 0xe0 && d < 0xa0) return 0;
        if (c == 0xed && d >= 0xa0) return 0;
    }
    if (need == 3) {
        unsigned char d = (unsigned char)s[1];
        if (c == 0xf0 && d < 0x90) return 0;
        if (c == 0xf4 && d >= 0x90) return 0;
        if (c > 0xf4) return 0;
    }
    return need + 1;
}

void mcp_put_json_str(mcp_out *o, const char *s)
{
    mcp_putc(o, '"');
    if (!s) s = "";
    while (*s) {
        unsigned char c = (unsigned char)*s;
        int n;
        if (c == '"' || c == '\\') { mcp_putc(o, '\\'); mcp_putc(o, (char)c); s++; }
        else if (c == '\n') { mcp_puts(o, "\\n"); s++; }
        else if (c == '\r') { mcp_puts(o, "\\r"); s++; }
        else if (c == '\t') { mcp_puts(o, "\\t"); s++; }
        else if (c < 0x20) { mcp_putc(o, '?'); s++; }
        else {
            n = utf8_seq(s);
            if (n < 1) { mcp_putc(o, '?'); s++; }
            else {
                while (n--) mcp_putc(o, *s++);
            }
        }
    }
    mcp_putc(o, '"');
}

void mcp_put_hex(mcp_out *o, const uint8_t *p, int n)
{
    static const char *hex = "0123456789abcdef";
    int i;
    mcp_putc(o, '"');
    for (i = 0; i < n; i++) {
        mcp_putc(o, hex[p[i] >> 4]);
        mcp_putc(o, hex[p[i] & 15]);
    }
    mcp_putc(o, '"');
}

void mcp_err_set(mcp_err *e, const char *code, const char *msg, int retryable, const char *outcome)
{
    memset(e, 0, sizeof(*e));
    strncpy(e->code, code, sizeof(e->code) - 1);
    strncpy(e->message, msg, sizeof(e->message) - 1);
    e->retryable = retryable;
    strncpy(e->outcome, outcome, sizeof(e->outcome) - 1);
}

void mcp_write_error(mcp_out *o, const mcp_err *e)
{
    mcp_puts(o, "{\"ok\":false,\"device_id\":");
    mcp_put_json_str(o, mcp_device_id);
    mcp_puts(o, ",\"boot_id\":");
    mcp_put_json_str(o, mcp_boot_id);
    mcp_puts(o, ",\"state_revision\":");
    mcp_put_i32(o, mcp_state_revision);
    mcp_puts(o, ",\"error\":{\"code\":");
    mcp_put_json_str(o, e->code);
    mcp_puts(o, ",\"message\":");
    mcp_put_json_str(o, e->message);
    mcp_puts(o, ",\"retryable\":");
    mcp_puts(o, e->retryable ? "true" : "false");
    mcp_puts(o, ",\"outcome\":");
    mcp_put_json_str(o, e->outcome);
    if (e->details[0]) {
        mcp_puts(o, ",\"details\":");
        mcp_puts(o, e->details);
    }
    mcp_puts(o, "}}");
}

void mcp_write_ok_prefix(mcp_out *o)
{
    mcp_puts(o, "{\"ok\":true,\"device_id\":");
    mcp_put_json_str(o, mcp_device_id);
    mcp_puts(o, ",\"boot_id\":");
    mcp_put_json_str(o, mcp_boot_id);
    mcp_puts(o, ",\"state_revision\":");
    mcp_put_i32(o, mcp_state_revision);
    mcp_puts(o, ",\"result\":");
}

void mcp_write_ok_suffix(mcp_out *o)
{
    mcp_putc(o, '}');
}

int mcp_cursor_u32(const char *cursor, uint32_t max_ok, uint32_t *out, mcp_err *err)
{
    const char *p;
    uint32_t v = 0;
    if (!cursor || !cursor[0]) {
        *out = 0;
        return 0;
    }
    p = cursor;
    if (*p < '0' || *p > '9') {
        mcp_err_set(err, "INVALID_ARGUMENT", "cursor is not an index", 0, "not_applied");
        return -1;
    }
    while (*p >= '0' && *p <= '9') {
        uint32_t digit = (uint32_t)(*p++ - '0');
        if (v > 429496729u || (v == 429496729u && digit > 5)) {
            mcp_err_set(err, "OUT_OF_RANGE", "cursor is too large", 0, "not_applied");
            return -1;
        }
        v = v * 10u + digit;
    }
    if (*p) {
        mcp_err_set(err, "INVALID_ARGUMENT", "cursor has trailing characters", 0, "not_applied");
        return -1;
    }
    if (v > max_ok) {
        mcp_err_set(err, "OUT_OF_RANGE", "cursor is past the end", 0, "not_applied");
        return -1;
    }
    *out = v;
    return 0;
}

int mcp_parse_i32(const char *s, int32_t *out)
{
    const char *p;
    int neg = 0;
    uint32_t v = 0;
    if (!s || !out) return -1;
    p = s;
    if (*p == '-') {
        neg = 1;
        p++;
    }
    if (*p < '0' || *p > '9') return -1;
    while (*p >= '0' && *p <= '9') {
        uint32_t digit = (uint32_t)(*p++ - '0');
        if (v > 214748364u || (v == 214748364u && digit > (neg ? 8u : 7u))) return -1;
        v = v * 10u + digit;
    }
    if (*p) return -1;
    if (neg && v == 2147483648u) {
        *out = (int32_t)(-2147483647 - 1);
        return 0;
    }
    *out = neg ? -(int32_t)v : (int32_t)v;
    return 0;
}
