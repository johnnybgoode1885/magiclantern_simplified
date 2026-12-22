#include "mcp_priv.h"

int json_utf8_ok(const char *s, int n)
{
    int i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        int need, j;
        if (c < 0x80) { i++; continue; }
        if ((c & 0xe0) == 0xc0) need = 1;
        else if ((c & 0xf0) == 0xe0) need = 2;
        else if ((c & 0xf8) == 0xf0) need = 3;
        else return 0;
        if (i + need >= n) return 0;
        if (need == 1 && c < 0xc2) return 0;
        for (j = 1; j <= need; j++) {
            unsigned char d = (unsigned char)s[i+j];
            if ((d & 0xc0) != 0x80) return 0;
        }
        if (need == 2) {
            unsigned char d = (unsigned char)s[i+1];
            if (c == 0xe0 && d < 0xa0) return 0;
            if (c == 0xed && d >= 0xa0) return 0;
        }
        if (need == 3) {
            unsigned char d = (unsigned char)s[i+1];
            if (c == 0xf0 && d < 0x90) return 0;
            if (c == 0xf4 && d >= 0x90) return 0;
            if (c > 0xf4) return 0;
        }
        i += need + 1;
    }
    return 1;
}

static void skip_ws(const char *s, int n, int *i)
{
    while (*i < n && (s[*i] == ' ' || s[*i] == '\t' || s[*i] == '\n' || s[*i] == '\r')) (*i)++;
}

static int parse_string(const char *s, int n, int *i, char *dst, int cap, int *outlen, mcp_err *err)
{
    int o = 0;
    if (*i >= n || s[*i] != '"') {
        mcp_err_set(err, "INVALID_ARGUMENT", "expected string", 0, "not_applied");
        return -1;
    }
    (*i)++;
    while (*i < n) {
        unsigned char c = (unsigned char)s[*i];
        if (c == '"') {
            (*i)++;
            if (dst && cap > 0) {
                if (o >= cap) {
                    mcp_err_set(err, "INVALID_ARGUMENT", "string truncated", 0, "not_applied");
                    return -1;
                }
                dst[o] = 0;
            }
            if (outlen) *outlen = o;
            return 0;
        }
        if (c < 0x20) {
            mcp_err_set(err, "INVALID_ARGUMENT", "control character in string", 0, "not_applied");
            return -1;
        }
        if (c == '\\') {
            (*i)++;
            if (*i >= n) break;
            c = (unsigned char)s[*i];
            if (c == '"' || c == '\\' || c == '/') { /* keep */ }
            else if (c == 'b') c = '\b';
            else if (c == 'f') c = '\f';
            else if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            else if (c == 'u') {
                int k, v = 0;
                if (*i + 4 >= n) {
                    mcp_err_set(err, "INVALID_ARGUMENT", "truncated unicode escape", 0, "not_applied");
                    return -1;
                }
                for (k = 1; k <= 4; k++) {
                    char h = s[*i + k];
                    v <<= 4;
                    if (h >= '0' && h <= '9') v |= h - '0';
                    else if (h >= 'a' && h <= 'f') v |= h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') v |= h - 'A' + 10;
                    else {
                        mcp_err_set(err, "INVALID_ARGUMENT", "bad unicode escape", 0, "not_applied");
                        return -1;
                    }
                }
                *i += 4;
                if (v == 0) {
                    mcp_err_set(err, "INVALID_ARGUMENT", "embedded NUL rejected", 0, "not_applied");
                    return -1;
                }
                if (v >= 0xd800 && v <= 0xdbff) {
                    int low = 0, k2;
                    unsigned char utf[4];
                    int u;
                    uint32_t cp;
                    if (*i + 6 >= n || s[*i + 1] != '\\' || s[*i + 2] != 'u') {
                        mcp_err_set(err, "INVALID_ARGUMENT", "unpaired surrogate rejected", 0, "not_applied");
                        return -1;
                    }
                    for (k2 = 1; k2 <= 4; k2++) {
                        char h = s[*i + 2 + k2];
                        low <<= 4;
                        if (h >= '0' && h <= '9') low |= h - '0';
                        else if (h >= 'a' && h <= 'f') low |= h - 'a' + 10;
                        else if (h >= 'A' && h <= 'F') low |= h - 'A' + 10;
                        else {
                            mcp_err_set(err, "INVALID_ARGUMENT", "bad unicode escape", 0, "not_applied");
                            return -1;
                        }
                    }
                    if (low < 0xdc00 || low > 0xdfff) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "unpaired surrogate rejected", 0, "not_applied");
                        return -1;
                    }
                    cp = 0x10000u + (((uint32_t)v - 0xd800u) << 10) + ((uint32_t)low - 0xdc00u);
                    utf[0] = (unsigned char)(0xf0 | (cp >> 18));
                    utf[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3f));
                    utf[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3f));
                    utf[3] = (unsigned char)(0x80 | (cp & 0x3f));
                    for (u = 0; u < 4; u++) {
                        if (dst && o + 1 < cap) dst[o] = (char)utf[u];
                        else if (dst && cap > 0) {
                            mcp_err_set(err, "INVALID_ARGUMENT", "string truncated", 0, "not_applied");
                            return -1;
                        }
                        o++;
                    }
                    *i += 6;
                    (*i)++;
                    if (o > 512) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "string too long", 0, "not_applied");
                        return -1;
                    }
                    continue;
                }
                if (v < 0x80) c = (unsigned char)v;
                else {
                    unsigned char utf[4];
                    int ulen = 0, u;
                    if (v < 0x800) {
                        utf[ulen++] = (unsigned char)(0xc0 | (v >> 6));
                        utf[ulen++] = (unsigned char)(0x80 | (v & 0x3f));
                    } else if (v >= 0xd800 && v <= 0xdfff) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "unpaired surrogate rejected", 0, "not_applied");
                        return -1;
                    } else {
                        utf[ulen++] = (unsigned char)(0xe0 | (v >> 12));
                        utf[ulen++] = (unsigned char)(0x80 | ((v >> 6) & 0x3f));
                        utf[ulen++] = (unsigned char)(0x80 | (v & 0x3f));
                    }
                    for (u = 0; u < ulen; u++) {
                        if (dst && o + 1 < cap) dst[o] = (char)utf[u];
                        else if (dst && cap > 0) {
                            mcp_err_set(err, "INVALID_ARGUMENT", "string truncated", 0, "not_applied");
                            return -1;
                        }
                        o++;
                    }
                    (*i)++;
                    if (o > 512) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "string too long", 0, "not_applied");
                        return -1;
                    }
                    continue;
                }
            } else {
                mcp_err_set(err, "INVALID_ARGUMENT", "bad escape", 0, "not_applied");
                return -1;
            }
        }
        if (c == 0) {
            mcp_err_set(err, "INVALID_ARGUMENT", "embedded NUL rejected", 0, "not_applied");
            return -1;
        }
        if (dst && cap > 0 && o + 1 >= cap) {
            mcp_err_set(err, "INVALID_ARGUMENT", "string truncated", 0, "not_applied");
            return -1;
        }
        if (dst && o + 1 < cap) dst[o] = (char)c;
        o++;
        (*i)++;
        if (o > 512) {
            mcp_err_set(err, "INVALID_ARGUMENT", "string too long", 0, "not_applied");
            return -1;
        }
    }
    mcp_err_set(err, "INVALID_ARGUMENT", "unterminated string", 0, "not_applied");
    return -1;
}

static int skip_value(const char *s, int n, int *i, int depth, int *tokens, mcp_err *err);

static int skip_object_or_array(const char *s, int n, int *i, int depth, int *tokens, mcp_err *err, char open, char close)
{
    if (depth > MCP_JSON_NEST) {
        mcp_err_set(err, "INVALID_ARGUMENT", "JSON nesting too deep", 0, "not_applied");
        return -1;
    }
    (*i)++;
    skip_ws(s, n, i);
    if (*i < n && s[*i] == close) { (*i)++; return 0; }
    /* This frame is live once per nesting level (up to MCP_JSON_NEST deep on
     * the worker stack), so keep only a hash and the source offset of each
     * key, and decode an earlier key again only when the hashes collide. */
    uint32_t seen_hash[16];
    int seen_at[16];
    int seen_n = 0;
    while (*i < n) {
        if (open == '{') {
            char key[48];
            int klen = 0, d, at = *i;
            uint32_t h = 2166136261u;
            if (parse_string(s, n, i, key, sizeof(key), &klen, err) < 0) return -1;
            for (d = 0; d < klen; d++) h = (h ^ (uint8_t)key[d]) * 16777619u;
            for (d = 0; d < seen_n; d++) {
                char prev[48];
                int pi = seen_at[d], plen = 0;
                if (seen_hash[d] != h) continue;
                if (parse_string(s, n, &pi, prev, sizeof(prev), &plen, err) < 0) return -1;
                if (plen == klen && memcmp(prev, key, (size_t)klen) == 0) {
                    mcp_err_set(err, "INVALID_ARGUMENT", "duplicate key", 0, "not_applied");
                    return -1;
                }
            }
            if (seen_n >= 16) {
                mcp_err_set(err, "INVALID_ARGUMENT", "too many nested keys", 0, "not_applied");
                return -1;
            }
            seen_hash[seen_n] = h;
            seen_at[seen_n] = at;
            seen_n++;
            skip_ws(s, n, i);
            if (*i >= n || s[*i] != ':') {
                mcp_err_set(err, "INVALID_ARGUMENT", "expected colon", 0, "not_applied");
                return -1;
            }
            (*i)++;
        }
        if (skip_value(s, n, i, depth + 1, tokens, err) < 0) return -1;
        skip_ws(s, n, i);
        if (*i < n && s[*i] == ',') { (*i)++; skip_ws(s, n, i); continue; }
        if (*i < n && s[*i] == close) { (*i)++; return 0; }
        mcp_err_set(err, "INVALID_ARGUMENT", "expected comma or close", 0, "not_applied");
        return -1;
    }
    mcp_err_set(err, "INVALID_ARGUMENT", "unterminated object", 0, "not_applied");
    return -1;
}

static int skip_value(const char *s, int n, int *i, int depth, int *tokens, mcp_err *err)
{
    skip_ws(s, n, i);
    (*tokens)++;
    if (*tokens > MCP_JSON_TOKENS) {
        mcp_err_set(err, "INVALID_ARGUMENT", "too many JSON tokens", 0, "not_applied");
        return -1;
    }
    if (*i >= n) {
        mcp_err_set(err, "INVALID_ARGUMENT", "truncated JSON", 0, "not_applied");
        return -1;
    }
    if (s[*i] == '"') {
        /* Validate only: nested values are re-parsed by their consumer, and a
         * 513-byte scratch copy here would sit on the stack at every level. */
        return parse_string(s, n, i, NULL, 0, NULL, err);
    }
    if (s[*i] == '{') return skip_object_or_array(s, n, i, depth, tokens, err, '{', '}');
    if (s[*i] == '[') return skip_object_or_array(s, n, i, depth, tokens, err, '[', ']');
    if (s[*i] == 't') {
        if (*i + 4 <= n && memcmp(s + *i, "true", 4) == 0) { *i += 4; return 0; }
    } else if (s[*i] == 'f') {
        if (*i + 5 <= n && memcmp(s + *i, "false", 5) == 0) { *i += 5; return 0; }
    } else if (s[*i] == 'n') {
        if (*i + 4 <= n && memcmp(s + *i, "null", 4) == 0) { *i += 4; return 0; }
    } else if (s[*i] == '-' || (s[*i] >= '0' && s[*i] <= '9')) {
        int start = *i;
        if (s[*i] == '-') (*i)++;
        if (*i >= n || s[*i] < '0' || s[*i] > '9') {
            mcp_err_set(err, "INVALID_ARGUMENT", "bad number", 0, "not_applied");
            return -1;
        }
        if (s[*i] == '0' && *i + 1 < n && s[*i+1] >= '0' && s[*i+1] <= '9') {
            mcp_err_set(err, "INVALID_ARGUMENT", "leading zero", 0, "not_applied");
            return -1;
        }
        while (*i < n && s[*i] >= '0' && s[*i] <= '9') (*i)++;
        if (*i < n && (s[*i] == '.' || s[*i] == 'e' || s[*i] == 'E')) {
            mcp_err_set(err, "INVALID_ARGUMENT", "floating point rejected", 0, "not_applied");
            return -1;
        }
        if (*i - start > 20) {
            mcp_err_set(err, "INVALID_ARGUMENT", "integer overflow", 0, "not_applied");
            return -1;
        }
        return 0;
    }
    mcp_err_set(err, "INVALID_ARGUMENT", "invalid JSON value", 0, "not_applied");
    return -1;
}

static int parse_number(const char *s, int n, int *i, int64_t *out, mcp_err *err)
{
    int neg = 0;
    uint64_t v = 0;
    int digits = 0;
    if (s[*i] == '-') { neg = 1; (*i)++; }
    if (*i >= n || s[*i] < '0' || s[*i] > '9') {
        mcp_err_set(err, "INVALID_ARGUMENT", "bad number", 0, "not_applied");
        return -1;
    }
    if (s[*i] == '0' && *i + 1 < n && s[*i+1] >= '0' && s[*i+1] <= '9') {
        mcp_err_set(err, "INVALID_ARGUMENT", "leading zero", 0, "not_applied");
        return -1;
    }
    while (*i < n && s[*i] >= '0' && s[*i] <= '9') {
        int d = s[*i] - '0';
        if (v > (UINT64_MAX - (uint64_t)d) / 10u) {
            mcp_err_set(err, "INVALID_ARGUMENT", "integer overflow", 0, "not_applied");
            return -1;
        }
        v = v * 10u + (uint64_t)d;
        digits++;
        (*i)++;
        if (digits > 19) {
            mcp_err_set(err, "INVALID_ARGUMENT", "integer overflow", 0, "not_applied");
            return -1;
        }
    }
    if (*i < n && (s[*i] == '.' || s[*i] == 'e' || s[*i] == 'E')) {
        mcp_err_set(err, "INVALID_ARGUMENT", "floating point rejected", 0, "not_applied");
        return -1;
    }
    if (!neg && v > 9223372036854775807ULL) {
        mcp_err_set(err, "INVALID_ARGUMENT", "integer overflow", 0, "not_applied");
        return -1;
    }
    if (neg && v > 9223372036854775808ULL) {
        mcp_err_set(err, "INVALID_ARGUMENT", "integer overflow", 0, "not_applied");
        return -1;
    }
    if (neg) *out = (v == 9223372036854775808ULL) ? (int64_t)(-9223372036854775807LL - 1) : -(int64_t)v;
    else *out = (int64_t)v;
    return 0;
}

int json_parse_object(const char *s, int n, jobject *o, mcp_err *err)
{
    int i = 0;
    memset(o, 0, sizeof(*o));
    if (n < 0 || n > MCP_JSON_MAX) {
        mcp_err_set(err, "INVALID_ARGUMENT", "JSON too large", 0, "not_applied");
        return -1;
    }
    if (!json_utf8_ok(s, n)) {
        mcp_err_set(err, "INVALID_ARGUMENT", "invalid UTF-8", 0, "not_applied");
        return -1;
    }
    skip_ws(s, n, &i);
    if (i >= n || s[i] != '{') {
        mcp_err_set(err, "INVALID_ARGUMENT", "expected object", 0, "not_applied");
        return -1;
    }
    i++;
    skip_ws(s, n, &i);
    if (i < n && s[i] == '}') {
        i++;
        skip_ws(s, n, &i);
        if (i != n) {
            mcp_err_set(err, "INVALID_ARGUMENT", "trailing JSON data", 0, "not_applied");
            return -1;
        }
        return 0;
    }
    while (i < n) {
        jfield *f;
        int klen = 0;
        int j;
        if (o->n >= (int)(sizeof(o->f) / sizeof(o->f[0]))) {
            mcp_err_set(err, "INVALID_ARGUMENT", "too many object keys", 0, "not_applied");
            return -1;
        }
        f = &o->f[o->n];
        memset(f, 0, sizeof(*f));
        if (parse_string(s, n, &i, f->key, sizeof(f->key), &klen, err) < 0) return -1;
        for (j = 0; j < o->n; j++) {
            if (strcmp(o->f[j].key, f->key) == 0) {
                mcp_err_set(err, "INVALID_ARGUMENT", "duplicate key", 0, "not_applied");
                return -1;
            }
        }
        skip_ws(s, n, &i);
        if (i >= n || s[i] != ':') {
            mcp_err_set(err, "INVALID_ARGUMENT", "expected colon", 0, "not_applied");
            return -1;
        }
        i++;
        skip_ws(s, n, &i);
        o->tokens++;
        if (o->tokens > MCP_JSON_TOKENS) {
            mcp_err_set(err, "INVALID_ARGUMENT", "too many JSON tokens", 0, "not_applied");
            return -1;
        }
        if (i >= n) {
            mcp_err_set(err, "INVALID_ARGUMENT", "truncated JSON", 0, "not_applied");
            return -1;
        }
        f->raw = s + i;
        if (s[i] == '"') {
            int slen = 0;
            int start_used = o->used;
            if (o->used + 513 > (int)sizeof(o->pool)) {
                mcp_err_set(err, "INVALID_ARGUMENT", "string pool exhausted", 0, "not_applied");
                return -1;
            }
            f->s = o->pool + o->used;
            if (parse_string(s, n, &i, f->s, 513, &slen, err) < 0) return -1;
            f->slen = slen;
            f->type = JV_STR;
            o->used = start_used + slen + 1;
        } else if (s[i] == '{') {
            int start = i;
            f->type = JV_OBJ;
            if (skip_object_or_array(s, n, &i, 1, &o->tokens, err, '{', '}') < 0) return -1;
            f->rawlen = i - start;
        } else if (s[i] == '[') {
            int start = i;
            f->type = JV_ARR;
            if (skip_object_or_array(s, n, &i, 1, &o->tokens, err, '[', ']') < 0) return -1;
            f->rawlen = i - start;
        } else if (s[i] == 't' || s[i] == 'f') {
            if (s[i] == 't' && i + 4 <= n && memcmp(s+i, "true", 4) == 0) { f->type = JV_BOOL; f->b = 1; i += 4; }
            else if (s[i] == 'f' && i + 5 <= n && memcmp(s+i, "false", 5) == 0) { f->type = JV_BOOL; f->b = 0; i += 5; }
            else { mcp_err_set(err, "INVALID_ARGUMENT", "bad boolean", 0, "not_applied"); return -1; }
        } else if (s[i] == 'n') {
            if (i + 4 <= n && memcmp(s+i, "null", 4) == 0) { f->type = JV_NULL; i += 4; }
            else { mcp_err_set(err, "INVALID_ARGUMENT", "bad null", 0, "not_applied"); return -1; }
        } else if (s[i] == '-' || (s[i] >= '0' && s[i] <= '9')) {
            f->type = JV_INT;
            if (parse_number(s, n, &i, &f->i, err) < 0) return -1;
        } else {
            mcp_err_set(err, "INVALID_ARGUMENT", "invalid JSON value", 0, "not_applied");
            return -1;
        }
        f->rawlen = (int)((s + i) - f->raw);
        o->n++;
        skip_ws(s, n, &i);
        if (i < n && s[i] == ',') { i++; skip_ws(s, n, &i); continue; }
        if (i < n && s[i] == '}') {
            i++;
            skip_ws(s, n, &i);
            if (i != n) {
                mcp_err_set(err, "INVALID_ARGUMENT", "trailing JSON data", 0, "not_applied");
                return -1;
            }
            return 0;
        }
        mcp_err_set(err, "INVALID_ARGUMENT", "expected comma or end", 0, "not_applied");
        return -1;
    }
    mcp_err_set(err, "INVALID_ARGUMENT", "unterminated object", 0, "not_applied");
    return -1;
}

const jfield *json_get(const jobject *o, const char *key)
{
    int i;
    if (!o || !key) return NULL;
    for (i = 0; i < o->n; i++)
        if (strcmp(o->f[i].key, key) == 0) return &o->f[i];
    return NULL;
}

int json_get_str(const jobject *o, const char *key, char *dst, int cap, int required, mcp_err *err)
{
    const jfield *f = json_get(o, key);
    /* Callers often ignore the result for optional fields: never leave dst
     * holding stale stack bytes, whatever path returns below. */
    if (dst && cap > 0) dst[0] = 0;
    if (!f) {
        if (required) {
            mcp_err_set(err, "INVALID_ARGUMENT", "missing required field", 0, "not_applied");
            return -1;
        }
        if (dst && cap) dst[0] = 0;
        return 0;
    }
    if (f->type != JV_STR) {
        mcp_err_set(err, "INVALID_ARGUMENT", "field must be string", 0, "not_applied");
        return -1;
    }
    if (dst && cap) {
        int n = f->slen;
        if (n >= cap) {
            mcp_err_set(err, "INVALID_ARGUMENT", "string field too long", 0, "not_applied");
            return -1;
        }
        memcpy(dst, f->s, (size_t)n);
        dst[n] = 0;
    }
    return 1;
}

int json_get_i32(const jobject *o, const char *key, int32_t *dst, int required, mcp_err *err)
{
    const jfield *f = json_get(o, key);
    if (!f) {
        if (required) {
            mcp_err_set(err, "INVALID_ARGUMENT", "missing required field", 0, "not_applied");
            return -1;
        }
        return 0;
    }
    if (f->type != JV_INT || f->i < -2147483648LL || f->i > 2147483647LL) {
        mcp_err_set(err, "INVALID_ARGUMENT", "field must be int32", 0, "not_applied");
        return -1;
    }
    *dst = (int32_t)f->i;
    return 1;
}

int json_get_u32(const jobject *o, const char *key, uint32_t *dst, int required, mcp_err *err)
{
    const jfield *f = json_get(o, key);
    if (!f) {
        if (required) {
            mcp_err_set(err, "INVALID_ARGUMENT", "missing required field", 0, "not_applied");
            return -1;
        }
        return 0;
    }
    if (f->type != JV_INT || f->i < 0 || f->i > 4294967295LL) {
        mcp_err_set(err, "INVALID_ARGUMENT", "field must be uint32", 0, "not_applied");
        return -1;
    }
    *dst = (uint32_t)f->i;
    return 1;
}

int json_get_bool(const jobject *o, const char *key, int *dst, int required, int defv, mcp_err *err)
{
    const jfield *f = json_get(o, key);
    if (!f) {
        if (required) {
            mcp_err_set(err, "INVALID_ARGUMENT", "missing required field", 0, "not_applied");
            return -1;
        }
        *dst = defv;
        return 0;
    }
    if (f->type != JV_BOOL) {
        mcp_err_set(err, "INVALID_ARGUMENT", "field must be boolean", 0, "not_applied");
        return -1;
    }
    *dst = f->b;
    return 1;
}

int json_reject_unknown(const jobject *o, const char **allowed, int nallowed, mcp_err *err)
{
    int i, j;
    for (i = 0; i < o->n; i++) {
        int ok = 0;
        if (strcmp(o->f[i].key, "op_id") == 0 || strcmp(o->f[i].key, "expected_revision") == 0 ||
            strcmp(o->f[i].key, "grant") == 0)
            continue;
        for (j = 0; j < nallowed; j++) {
            if (strcmp(o->f[i].key, allowed[j]) == 0) { ok = 1; break; }
        }
        if (!ok) {
            mcp_err_set(err, "INVALID_ARGUMENT", "unknown input field", 0, "not_applied");
            return -1;
        }
    }
    return 0;
}
