#include "mcp_priv.h"

void mcp_digest_args(const char *raw, int n, char out[65])
{
    sha256_hex((const uint8_t *)raw, (uint32_t)n, out);
}

static uint32_t grant_seen[128];
static int grant_seen_n;
static uint32_t grant_seen_max;

void mcp_grant_reset(void)
{
    grant_seen_n = 0;
    grant_seen_max = 0;
    memset(grant_seen, 0, sizeof(grant_seen));
}

int mcp_grant_ok(const char *grant, const char *op_id, const char *tool, const char *digest)
{
    uint8_t mac[32];
    char expect[65];
    char msg[360];
    mcp_out o;
    int i;
    const char *p;
    uint32_t expiry = 0, counter = 0;
    static const char *hex = "0123456789abcdef";
    if (!grant || strlen(grant) < 64) return 0;
    p = grant + 64;
    if (*p != ':') return 0;
    p++;
    while (*p >= '0' && *p <= '9') expiry = expiry * 10u + (uint32_t)(*p++ - '0');
    if (*p != ':') return 0;
    p++;
    while (*p >= '0' && *p <= '9') counter = counter * 10u + (uint32_t)(*p++ - '0');
    if (*p) return 0;
    if (!expiry || expiry < 1700000000u) return 0;
    {
        uint32_t now = plat_unix_time();
        if (!now || expiry < now) return 0;
        if (expiry > now + 120u) return 0;
    }
    if (!counter) return 0;
    for (i = 0; i < grant_seen_n; i++) if (grant_seen[i] == counter) return 0;
    mcp_out_init(&o, msg, sizeof(msg));
    mcp_puts(&o, mcp_boot_id);
    mcp_putc(&o, '|');
    mcp_puts(&o, mcp_lease_id);
    mcp_putc(&o, '|');
    mcp_puts(&o, op_id ? op_id : "");
    mcp_putc(&o, '|');
    mcp_puts(&o, tool);
    mcp_putc(&o, '|');
    mcp_puts(&o, digest);
    mcp_putc(&o, '|');
    mcp_put_u32(&o, mcp_lease_challenge);
    mcp_putc(&o, '|');
    mcp_put_i32(&o, mcp_host_signed_profile >= 0 ? mcp_host_signed_profile : (mcp_host_profile >= 0 ? mcp_host_profile : plat_profile()));
    mcp_putc(&o, '|');
    mcp_put_u32(&o, expiry);
    mcp_putc(&o, '|');
    mcp_put_u32(&o, counter);
    if (hmac_sha256(plat_session_key(), 32, (const uint8_t *)msg, (uint32_t)o.len, mac) < 0) return 0;
    for (i = 0; i < 32; i++) {
        expect[i*2] = hex[mac[i] >> 4];
        expect[i*2+1] = hex[mac[i] & 15];
    }
    expect[64] = 0;
    if (!ct_equal((const uint8_t *)expect, (const uint8_t *)grant, 64)) return 0;
    if (counter <= grant_seen_max) return 0;
    grant_seen_max = counter;
    if (grant_seen_n < 128) grant_seen[grant_seen_n++] = counter;
    return 1;
}

static int schema_has_property(const char *schema, const char *key)
{
    const char *p;
    int depth = 0;
    if (!schema || !key) return 0;
    p = strstr(schema, "\"properties\":{");
    if (!p) return 0;
    p = strchr(p, '{');
    if (!p) return 0;
    p++;
    while (*p) {
        if (*p == '{' || *p == '[') { depth++; p++; continue; }
        if (*p == '}' || *p == ']') {
            if (depth == 0) break;
            depth--;
            p++;
            continue;
        }
        if (depth == 0 && *p == '"') {
            char name[48];
            int n = 0;
            p++;
            while (*p && *p != '"' && n + 1 < (int)sizeof(name)) name[n++] = *p++;
            name[n] = 0;
            if (*p == '"') p++;
            while (*p == ' ') p++;
            if (*p == ':' && strcmp(name, key) == 0) return 1;
            continue;
        }
        p++;
    }
    return 0;
}

static const char *schema_top_required(const char *schema)
{
    const char *p = schema;
    int depth = 0;
    if (!schema) return NULL;
    while (*p) {
        if (*p == '"') {
            const char *start = p + 1;
            p++;
            while (*p && *p != '"') {
                if (*p == '\\' && p[1]) p++;
                p++;
            }
            if (depth == 1 && strncmp(start, "required\"", 9) == 0) {
                const char *q = p + 1;
                while (*q == ' ' || *q == ':') q++;
                if (*q == '[') return q;
            }
            if (*p == '"') p++;
            continue;
        }
        if (*p == '{' || *p == '[') depth++;
        else if (*p == '}' || *p == ']') depth--;
        p++;
    }
    return NULL;
}

static int schema_required_present(const char *schema, const jobject *args, mcp_err *err)
{
    const char *p;
    if (!schema) return 0;
    p = schema_top_required(schema);
    if (!p) return 0;
    p++;
    while (*p && *p != ']') {
        if (*p == '"') {
            char name[48];
            int n = 0;
            p++;
            while (*p && *p != '"' && n + 1 < (int)sizeof(name)) name[n++] = *p++;
            name[n] = 0;
            if (*p == '"') p++;
            if (!json_get(args, name)) {
                mcp_err_set(err, "INVALID_ARGUMENT", "missing required field", 0, "not_applied");
                return -1;
            }
            continue;
        }
        p++;
    }
    return 0;
}

static const char *schema_prop_body(const char *schema, const char *key)
{
    const char *p;
    int depth = 0;
    char want[52];
    int wn;
    if (!schema || !key) return NULL;
    p = strstr(schema, "\"properties\":{");
    if (!p) return NULL;
    p = strchr(p, '{');
    if (!p) return NULL;
    wn = 0;
    want[wn++] = '"';
    while (key[0] && wn + 2 < (int)sizeof(want)) want[wn++] = *key++;
    want[wn++] = '"';
    want[wn] = 0;
    p++;
    while (*p) {
        if (*p == '{' || *p == '[') { depth++; p++; continue; }
        if (*p == '}' || *p == ']') {
            if (depth == 0) break;
            depth--;
            p++;
            continue;
        }
        if (depth == 0 && *p == '"') {
            const char *start = p;
            p++;
            while (*p && *p != '"') p++;
            if (*p == '"') p++;
            while (*p == ' ') p++;
            if (*p == ':' && (int)(p - start) >= wn && strncmp(start, want, (size_t)wn) == 0) {
                p++;
                while (*p == ' ') p++;
                return p;
            }
            continue;
        }
        p++;
    }
    return NULL;
}

static const char *schema_value_end(const char *body)
{
    int depth = 0;
    const char *p = body;
    if (!body) return body;
    if (*p == '{' || *p == '[') {
        do {
            if (*p == '"') {
                p++;
                while (*p && *p != '"') {
                    if (*p == '\\' && p[1]) p++;
                    p++;
                }
                if (*p) p++;
                continue;
            }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') {
                depth--;
                if (depth == 0) return p + 1;
            }
            if (*p) p++;
        } while (*p && depth > 0);
        return p;
    }
    while (*p && *p != ',' && *p != '}') p++;
    return p;
}

static int schema_number_after(const char *body, const char *key, int64_t *out)
{
    const char *p = strstr(body, key);
    const char *limit = schema_value_end(body);
    if (!p || p >= limit) return 0;
    p = strchr(p, ':');
    if (!p) return 0;
    p++;
    while (*p == ' ') p++;
    *out = 0;
    if (*p == '-') {
        p++;
        while (*p >= '0' && *p <= '9') *out = *out * 10 - (*p++ - '0');
        return 1;
    }
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9') *out = *out * 10 + (*p++ - '0');
    return 1;
}

static int schema_enum_ok(const char *body, const jfield *f)
{
    const char *p = strstr(body, "\"enum\":[");
    const char *limit = schema_value_end(body);
    if (!p || p >= limit) return 1;
    p += 8;
    while (*p && *p != ']') {
        if (*p == '"') {
            char val[64];
            int n = 0;
            p++;
            while (*p && *p != '"' && n + 1 < (int)sizeof(val)) val[n++] = *p++;
            val[n] = 0;
            if (*p == '"') p++;
            if (f->type == JV_STR && strcmp(f->s, val) == 0) return 1;
            continue;
        }
        p++;
    }
    return 0;
}

static int schema_own_type(const char *body, const char *type)
{
    const char *p = body;
    const char *limit = schema_value_end(body);
    int depth = 0;
    size_t n = strlen(type);
    if (!body) return 0;
    if (*p == '{') {
        p++;
        depth = 1;
    }
    while (p < limit) {
        if (*p == '{' || *p == '[') depth++;
        else if (*p == '}' || *p == ']') depth--;
        else if ((depth == 1 || depth == 0) && strncmp(p, "\"type\":\"", 8) == 0) {
            p += 8;
            return strncmp(p, type, n) == 0 && p[n] == '"';
        }
        p++;
    }
    return 0;
}

static int schema_check_field(const char *schema, const jfield *f, mcp_err *err)
{
    const char *body = schema_prop_body(schema, f->key);
    int64_t bound = 0;
    if (!body) return 0;
    if (schema_own_type(body, "string") && f->type != JV_STR) {
        mcp_err_set(err, "INVALID_ARGUMENT", "field must be string", 0, "not_applied");
        return -1;
    }
    if (schema_own_type(body, "integer") && f->type != JV_INT) {
        mcp_err_set(err, "INVALID_ARGUMENT", "field must be integer", 0, "not_applied");
        return -1;
    }
    if (schema_own_type(body, "boolean") && f->type != JV_BOOL) {
        mcp_err_set(err, "INVALID_ARGUMENT", "field must be boolean", 0, "not_applied");
        return -1;
    }
    if (schema_own_type(body, "array") && f->type != JV_ARR) {
        mcp_err_set(err, "INVALID_ARGUMENT", "field must be array", 0, "not_applied");
        return -1;
    }
    if (schema_own_type(body, "object") && f->type != JV_OBJ) {
        mcp_err_set(err, "INVALID_ARGUMENT", "field must be object", 0, "not_applied");
        return -1;
    }
    if (f->type == JV_STR && !schema_enum_ok(body, f)) {
        mcp_err_set(err, "INVALID_ARGUMENT", "field is not an allowed enum value", 0, "not_applied");
        return -1;
    }
    if (f->type == JV_STR && schema_number_after(body, "\"maxLength\"", &bound) && f->slen > bound) {
        mcp_err_set(err, "OUT_OF_RANGE", "string exceeds maxLength", 0, "not_applied");
        return -1;
    }
    if (f->type == JV_INT && schema_number_after(body, "\"minimum\"", &bound) && f->i < bound) {
        mcp_err_set(err, "OUT_OF_RANGE", "integer below minimum", 0, "not_applied");
        return -1;
    }
    if (f->type == JV_INT && schema_number_after(body, "\"maximum\"", &bound) && f->i > bound) {
        mcp_err_set(err, "OUT_OF_RANGE", "integer above maximum", 0, "not_applied");
        return -1;
    }
    if (f->type == JV_ARR && f->raw) {
        int items = 0, depth = 0, i;
        int64_t max_items = 0, min_items = 0;
        int has_max = schema_number_after(body, "\"maxItems\"", &max_items);
        int has_min = schema_number_after(body, "\"minItems\"", &min_items);
        const char *items_schema = strstr(body, "\"items\":");
        for (i = 0; i < f->rawlen; i++) {
            char c = f->raw[i];
            if (c == '{' || c == '[') {
                if (depth == 1) items++;
                depth++;
            } else if (c == '}' || c == ']') {
                depth--;
            } else if (depth == 1 && c != ' ' && c != ',' && c != '\n' && c != '\t') {
                if (i == 0 || f->raw[i-1] == '[' || f->raw[i-1] == ',' || f->raw[i-1] == ' ') {
                    if (c != '{' && c != '[') items++;
                    while (i + 1 < f->rawlen && f->raw[i+1] != ',' && f->raw[i+1] != ']') i++;
                }
            }
        }
        if (has_max && items > max_items) {
            mcp_err_set(err, "OUT_OF_RANGE", "array exceeds maxItems", 0, "not_applied");
            return -1;
        }
        if (has_min && items < min_items) {
            mcp_err_set(err, "OUT_OF_RANGE", "array below minItems", 0, "not_applied");
            return -1;
        }
        if (items_schema) {
            const char *item_type = strstr(items_schema, "\"type\":\"");
            if (item_type && strncmp(item_type, "\"type\":\"string\"", 15) == 0) {
            for (i = 0; i < f->rawlen; i++) {
                if (f->raw[i] == '"') {
                    i++;
                    while (i < f->rawlen && f->raw[i] != '"') {
                        if (f->raw[i] == '\\' && i + 1 < f->rawlen) i++;
                        i++;
                    }
                    continue;
                }
                if ((f->raw[i] >= '0' && f->raw[i] <= '9') || f->raw[i] == '-' ||
                    f->raw[i] == 't' || f->raw[i] == 'f' || f->raw[i] == 'n' || f->raw[i] == '{') {
                    mcp_err_set(err, "INVALID_ARGUMENT", "array item must be string", 0, "not_applied");
                    return -1;
                }
            }
            }
        }
    }
    return 0;
}

int mcp_reject_unknown_schema(const struct mcp_tool_desc *tool, const jobject *args, mcp_err *err)
{
    int i;
    if (!tool || !args) return 0;
    if (schema_required_present(tool->schema, args, err) < 0) return -1;
    for (i = 0; i < args->n; i++) {
        const char *key = args->f[i].key;
        if (strcmp(key, "op_id") == 0 || strcmp(key, "expected_revision") == 0 ||
            strcmp(key, "grant") == 0)
            continue;
        if (!schema_has_property(tool->schema, key)) {
            mcp_err_set(err, "INVALID_ARGUMENT", "unknown input field", 0, "not_applied");
            return -1;
        }
        if (schema_check_field(tool->schema, &args->f[i], err) < 0) return -1;
    }
    return 0;
}

int mcp_policy_check(const struct mcp_tool_desc *tool, const jobject *args, const jobject *env, const char *digest, mcp_err *err)
{
    char op_id[48];
    char grant[128];
    (void)args;
    if (strcmp(tool->name, "fs_transfer_close") == 0) return 0;
    if (tool->host_only && !plat_is_fake()) {
        /* Host tools are executed on the host adapter. Camera rejects them. */
        mcp_err_set(err, "UNSUPPORTED", "host-only tool", 0, "not_applied");
        return -1;
    }
    if (mcp_lease_finalize_only) {
        if (strcmp(tool->name, "video_stop") != 0 &&
            strcmp(tool->name, "video_status") != 0 &&
            strcmp(tool->name, "camera_info") != 0 &&
            strcmp(tool->name, "camera_state") != 0 &&
            strcmp(tool->name, "camera_capabilities") != 0 &&
            strcmp(tool->name, "power_status") != 0 &&
            strcmp(tool->name, "events_poll") != 0 &&
            strcmp(tool->name, "job_get") != 0 &&
            strcmp(tool->name, "job_list") != 0) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE",
                        "lease expired; only video_stop (and status reads) until the clip is finalized",
                        0, "not_applied");
            return -1;
        }
    }
    if (tool->read_only && tool->profile == 0) return 0;
    {
        int need_profile = tool->profile;
        int overwrite = 0;
        json_get_bool(args, "overwrite", &overwrite, 0, 0, err);
        /* Overwrite replaces an existing file; require destructive profile (≥2). */
        if (overwrite && need_profile < 2) need_profile = 2;
        if (!plat_writes_unlocked() && need_profile > 0) {
            mcp_err_set(err, "PERMISSION_DENIED", "firmware is locked read-only", 0, "not_applied");
            return -1;
        }
        if (mcp_host_profile >= 0 && mcp_host_profile < need_profile) {
            mcp_err_set(err, "PERMISSION_DENIED", "operator profile does not allow this tool", 0, "not_applied");
            return -1;
        }
        if (plat_profile() < need_profile) {
            mcp_err_set(err, "PERMISSION_DENIED", "operator profile does not allow this tool", 0, "not_applied");
            return -1;
        }
    }
    {
        const jfield *rev = json_get(args, "expected_revision");
        if (!rev) rev = json_get(env, "expected_revision");
        if (rev && rev->type != JV_INT) {
            mcp_err_set(err, "INVALID_ARGUMENT", "expected_revision must be an integer", 0, "not_applied");
            return -1;
        }
        if (rev && rev->type == JV_INT && (int)rev->i != mcp_state_revision) {
            mcp_err_set(err, "CONFLICT", "expected_revision does not match camera state", 0, "not_applied");
            return -1;
        }
    }
    if (tool->read_only) return 0;
    if (json_get_str(env, "op_id", op_id, sizeof(op_id), 1, err) < 0 || !op_id[0] || op_id[0] == ' ') {
        mcp_err_set(err, "APPROVAL_REQUIRED", "mutation requires host-injected op_id", 0, "not_applied");
        return -1;
    }
    {
        int persist = 0;
        int overwrite = 0;
        json_get_bool(args, "persist", &persist, 0, 0, err);
        json_get_bool(args, "overwrite", &overwrite, 0, 0, err);
        if (!plat_is_fake() && (tool->profile >= 2 || overwrite)) {
            if (!mcp_priv_confirm) {
                mcp_err_set(err, "APPROVAL_REQUIRED", "local confirmation required", 0, "not_applied");
                return -1;
            }
        }
        if (tool->profile >= 2 || persist || overwrite || strcmp(tool->name, "ml_settings_save") == 0) {
            if (json_get_str(env, "grant", grant, sizeof(grant), 1, err) < 0) {
                mcp_err_set(err, "APPROVAL_REQUIRED", "privileged mutation requires operator grant", 0, "not_applied");
                return -1;
            }
            if (!digest || !mcp_grant_ok(grant, op_id, tool->name, digest)) {
                mcp_err_set(err, "PERMISSION_DENIED", "grant rejected", 0, "not_applied");
                return -1;
            }
            if (!plat_is_fake() && (tool->profile >= 2 || overwrite)) mcp_priv_confirm = 0;
            return 0;
        }
    }
    return 0;
}
