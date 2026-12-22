#include "mcp_priv.h"

static void jsonrpc_error(char *out, int cap, int *out_len, const char *id_raw, int id_len, int code, const char *msg)
{
    mcp_out o;
    mcp_out_init(&o, out, cap);
    mcp_puts(&o, "{\"jsonrpc\":\"2.0\",\"id\":");
    if (id_raw && id_len > 0) mcp_putn(&o, id_raw, id_len);
    else mcp_puts(&o, "null");
    mcp_puts(&o, ",\"error\":{\"code\":");
    mcp_put_i32(&o, code);
    mcp_puts(&o, ",\"message\":");
    mcp_put_json_str(&o, msg);
    mcp_puts(&o, "}}");
    *out_len = o.len;
}

static void jsonrpc_result(char *out, int cap, int *out_len, const char *id_raw, int id_len, const char *result)
{
    mcp_out o;
    mcp_out_init(&o, out, cap);
    mcp_puts(&o, "{\"jsonrpc\":\"2.0\",\"id\":");
    if (id_raw && id_len > 0) mcp_putn(&o, id_raw, id_len);
    else mcp_puts(&o, "null");
    mcp_puts(&o, ",\"result\":");
    mcp_puts(&o, result);
    mcp_putc(&o, '}');
    if (o.err) {
        /* Never hand the host a reply cut mid-token. */
        jsonrpc_error(out, cap, out_len, id_raw, id_len, -32603, "result exceeded output limit");
        return;
    }
    *out_len = o.len;
}

/* A tool body appears twice in the reply (escaped text and structuredContent),
 * so half a frame is the most that can ever be sent. */
static char payload[MCP_JSON_MAX / 2];

/* Builds the tools/call reply straight into out. Returns the end of the result
 * object and sets *start to its beginning, or -1 if it does not fit. */
static int tool_reply(char *out, int cap, int *out_len, const char *id_raw, int id_len,
                      int is_error, int *start)
{
    mcp_out o;
    int end;
    mcp_out_init(&o, out, cap);
    mcp_puts(&o, "{\"jsonrpc\":\"2.0\",\"id\":");
    if (id_raw && id_len > 0) mcp_putn(&o, id_raw, id_len);
    else mcp_puts(&o, "null");
    mcp_puts(&o, ",\"result\":");
    *start = o.len;
    mcp_puts(&o, "{\"content\":[{\"type\":\"text\",\"text\":");
    mcp_put_json_str(&o, payload);
    mcp_puts(&o, "}],\"structuredContent\":");
    mcp_puts(&o, payload);
    mcp_puts(&o, is_error ? ",\"isError\":true}" : ",\"isError\":false}");
    end = o.len;
    mcp_putc(&o, '}');
    if (o.err) return -1;
    *out_len = o.len;
    return end;
}

static int tool_error(char *out, int cap, int *out_len, const char *id_raw, int id_len,
                      const mcp_err *err, int *start)
{
    mcp_out body;
    int end;
    mcp_out_init(&body, payload, sizeof(payload));
    mcp_write_error(&body, err);
    end = tool_reply(out, cap, out_len, id_raw, id_len, 1, start);
    if (end < 0) jsonrpc_error(out, cap, out_len, id_raw, id_len, -32603, "result exceeded output limit");
    return end;
}

/* Rebuild a cached reply around its stored body; tool_reply is deterministic. */
static void tool_replay(char *out, int cap, int *out_len, const char *id_raw, int id_len,
                        const char *body, int is_error)
{
    int start = 0;
    strncpy(payload, body, sizeof(payload) - 1);
    payload[sizeof(payload) - 1] = 0;
    if (tool_reply(out, cap, out_len, id_raw, id_len, is_error, &start) < 0)
        jsonrpc_error(out, cap, out_len, id_raw, id_len, -32603, "result exceeded output limit");
}

static int tools_list(const jobject *params, char *buf, int cap, mcp_err *err)
{
    mcp_out o;
    char cursor[32];
    int start = 0, i, emitted = 0, limit = 16, last = 0;
    int32_t want = 16;
    mcp_out_init(&o, buf, cap);
    cursor[0] = 0;
    if (params) {
        if (json_get_str(params, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        {
            uint32_t start_u = 0;
            if (mcp_cursor_u32(cursor, (uint32_t)mcp_tool_count, &start_u, err) < 0) return -1;
            start = (int)start_u;
        }
        {
            int got = json_get_i32(params, "limit", &want, 0, err);
            if (got < 0) return -1;
            if (got > 0) {
                if (want < 1 || want > 32) {
                    mcp_err_set(err, "OUT_OF_RANGE", "tools/list limit must be 1..32", 0, "not_applied");
                    return -1;
                }
                limit = want;
            }
        }
    }
    last = start;
    mcp_puts(&o, "{\"tools\":[");
    for (i = start; i < mcp_tool_count && emitted < limit; i++) {
        const struct mcp_tool_desc *t = &mcp_tools[i];
        last = i + 1;
        if (t->host_only && !plat_is_fake()) continue;
        if (emitted) mcp_putc(&o, ',');
        mcp_puts(&o, "{\"name\":");
        mcp_put_json_str(&o, t->name);
        mcp_puts(&o, ",\"description\":");
        mcp_put_json_str(&o, t->description);
        mcp_puts(&o, ",\"inputSchema\":");
        mcp_put_schema(&o, t->schema);
        mcp_puts(&o, ",\"annotations\":{\"readOnlyHint\":");
        mcp_puts(&o, t->read_only ? "true" : "false");
        mcp_puts(&o, ",\"destructiveHint\":");
        mcp_puts(&o, t->destructive ? "true" : "false");
        mcp_puts(&o, ",\"idempotentHint\":");
        mcp_puts(&o, t->idempotent ? "true" : "false");
        mcp_puts(&o, ",\"openWorldHint\":false}}");
        emitted++;
        if (o.err) {
            mcp_err_set(err, "INTERNAL", "tools/list exceeded output limit", 0, "not_applied");
            return -1;
        }
    }
    mcp_puts(&o, "]");
    if (last < mcp_tool_count) {
        mcp_puts(&o, ",\"nextCursor\":\"");
        mcp_put_i32(&o, last);
        mcp_putc(&o, '"');
    }
    mcp_putc(&o, '}');
    if (o.err) {
        mcp_err_set(err, "INTERNAL", "tools/list exceeded output limit", 0, "not_applied");
        return -1;
    }
    return 0;
}

/* One guaranteed reply buffer covers allocation failure after a mutation.
 * Before another mutation can run, move that reply into owned storage. */
static char emergency_reply[MCP_JSON_MAX / 2];
static mcp_nonce *emergency_owner;

void nonce_reset(void)
{
    for (int i = 0; i < MCP_NONCE; i++) {
        char *reply = mcp_nonces[i].result;
        if (reply && reply != emergency_reply) plat_free(reply);
    }
    emergency_owner = NULL;
    memset(mcp_nonces, 0, sizeof(mcp_nonces));
}

static char *copy_reply(const char *result)
{
    size_t bytes = strlen(result) + 1;
    char *copy = plat_alloc(bytes);
    if (copy) memcpy(copy, result, bytes);
    return copy;
}

static void digest_bin(const char *hex, uint8_t out[32])
{
    int i;
    for (i = 0; i < 32; i++) {
        int hi = hex[2 * i], lo = hex[2 * i + 1];
        hi = hi <= '9' ? hi - '0' : (hi | 0x20) - 'a' + 10;
        lo = lo <= '9' ? lo - '0' : (lo | 0x20) - 'a' + 10;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
}

static int nonce_lookup(const char *op_id, const char *tool, const char *digest,
                        const char **cached, int *is_error, mcp_err *err)
{
    int i;
    uint8_t bin[32];
    if (!op_id || !op_id[0]) return 0;
    digest_bin(digest, bin);
    for (i = 0; i < MCP_NONCE; i++) {
        if (mcp_nonces[i].used && strcmp(mcp_nonces[i].op_id, op_id) == 0) {
            if (!mcp_nonces[i].tool) return 0;
            if (strcmp(mcp_nonces[i].tool, tool) != 0 || memcmp(mcp_nonces[i].digest, bin, 32) != 0) {
                mcp_err_set(err, "CONFLICT", "op_id reused with different input", 0, "not_applied");
                return -1;
            }
            *cached = mcp_nonces[i].result;
            *is_error = mcp_nonces[i].is_error;
            return 1;
        }
    }
    return 0;
}

/* Dispatch is serial, so every other entry is committed when this runs.
 * When full, the oldest entry is dropped: replay covers the last MCP_NONCE
 * mutations of the lease. */
int nonce_reserve(const char *op_id, mcp_err *err)
{
    static uint32_t next_seq = 1;
    int i, oldest = -1;
    if (!op_id || !op_id[0]) return 0;
    for (i = 0; i < MCP_NONCE; i++) {
        if (mcp_nonces[i].used && strcmp(mcp_nonces[i].op_id, op_id) == 0) return 0;
    }
    if (emergency_owner) {
        char *copy = copy_reply(emergency_reply);
        if (!copy) {
            mcp_err_set(err, "BUSY", "cannot reserve replay storage", 1, "not_applied");
            return -1;
        }
        emergency_owner->result = copy;
        emergency_owner = NULL;
    }
    for (i = 0; i < MCP_NONCE; i++) {
        if (!mcp_nonces[i].used) break;
        if (oldest < 0 || (int32_t)(mcp_nonces[i].seq - mcp_nonces[oldest].seq) < 0) oldest = i;
    }
    if (i == MCP_NONCE) {
        i = oldest;
        if (mcp_nonces[i].result && mcp_nonces[i].result != emergency_reply) plat_free(mcp_nonces[i].result);
    }
    memset(&mcp_nonces[i], 0, sizeof(mcp_nonces[i]));
    mcp_nonces[i].used = 1;
    mcp_nonces[i].seq = next_seq++;
    strncpy(mcp_nonces[i].op_id, op_id, sizeof(mcp_nonces[i].op_id) - 1);
    return 0;
}

void nonce_commit(const char *op_id, const char *tool, const char *digest, const char *result, int is_error)
{
    int i;
    if (!op_id || !op_id[0]) return;
    for (i = 0; i < MCP_NONCE; i++) {
        if (mcp_nonces[i].used && strcmp(mcp_nonces[i].op_id, op_id) == 0) {
            mcp_nonces[i].tool = tool;
            digest_bin(digest, mcp_nonces[i].digest);
            mcp_nonces[i].is_error = (uint8_t)(is_error ? 1 : 0);
            mcp_nonces[i].result = copy_reply(result);
            if (!mcp_nonces[i].result) {
                memcpy(emergency_reply, result, strlen(result) + 1);
                mcp_nonces[i].result = emergency_reply;
                emergency_owner = &mcp_nonces[i];
            }
            return;
        }
    }
}

int mcp_jsonrpc(const char *in, int in_len, char *out, int out_cap, int *out_len)
{
    /* Two parsed objects: obj_a holds the request, then the tool arguments;
     * obj_b holds params, then the _mcp envelope. Raw spans are copied out
     * before an object is reused. */
    static jobject obj_a, obj_b;
    jobject *const req = &obj_a, *const params = &obj_b, *const args = &obj_a;
    const jobject *env = args;
    mcp_err err;
    const jfield *id, *method, *p;
    const char *a_raw = NULL, *p_raw = NULL;
    int a_len = 0, p_len = 0, a_obj = 0, have_params = 0;
    char method_name[40];
    char id_raw[96];
    int start = 0, end;
    int id_len = 0;
    memset(&err, 0, sizeof(err));
    *out_len = 0;
    if (json_parse_object(in, in_len, req, &err) < 0) {
        jsonrpc_error(out, out_cap, out_len, NULL, 0, -32700, err.message[0] ? err.message : "parse error");
        return 0;
    }
    {
        const jfield *ver = json_get(req, "jsonrpc");
        if (!ver || ver->type != JV_STR || strcmp(ver->s, "2.0") != 0) {
            jsonrpc_error(out, out_cap, out_len, NULL, 0, -32600, "invalid request");
            return 0;
        }
    }
    id = json_get(req, "id");
    if (id) {
        mcp_out io;
        mcp_out_init(&io, id_raw, sizeof(id_raw));
        if (id->type == JV_INT) {
            if (id->raw && id->rawlen > 0 && id->rawlen < (int)sizeof(id_raw) - 1)
                mcp_putn(&io, id->raw, id->rawlen);
            else mcp_put_i32(&io, (int32_t)id->i);
        }
        else if (id->type == JV_STR) mcp_put_json_str(&io, id->s);
        else mcp_puts(&io, "null");
        if (io.err) {
            jsonrpc_error(out, out_cap, out_len, NULL, 0, -32600, "id too long");
            return 0;
        }
        id_len = io.len;
    }
    method = json_get(req, "method");
    if (!method || method->type != JV_STR) {
        jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32600, "missing method");
        return 0;
    }
    strncpy(method_name, method->s, sizeof(method_name) - 1);
    method_name[sizeof(method_name) - 1] = 0;
    p = json_get(req, "params");
    if (p && p->type == JV_OBJ) {
        have_params = 1;
        p_raw = p->raw;
        p_len = p->rawlen;
    }
    memset(params, 0, sizeof(*params));
    if (have_params) {
        if (json_parse_object(p_raw, p_len, params, &err) < 0) {
            jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32602, err.message);
            return 0;
        }
    }
    if (strcmp(method_name, "ping") == 0) {
        jsonrpc_result(out, out_cap, out_len, id_raw, id_len, "{}");
        return 0;
    }
    if (strcmp(method_name, "tools/list") == 0) {
        /* Rendered straight into out: a full page is larger than payload. Parsed
         * strings live in the object pool, so writing over the request is safe. */
        mcp_out o;
        mcp_out_init(&o, out, out_cap);
        mcp_puts(&o, "{\"jsonrpc\":\"2.0\",\"id\":");
        if (id_len > 0) mcp_putn(&o, id_raw, id_len);
        else mcp_puts(&o, "null");
        mcp_puts(&o, ",\"result\":");
        if (o.err || tools_list(have_params ? params : NULL, out + o.len, out_cap - o.len - 1, &err) < 0) {
            jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32602, o.err ? "tools/list exceeded output limit" : err.message);
            return 0;
        }
        o.len += (int)strlen(out + o.len);
        mcp_putc(&o, '}');
        *out_len = o.len;
        return 0;
    }
    if (strcmp(method_name, "tools/call") == 0) {
        char name[64];
        const struct mcp_tool_desc *tool;
        mcp_out body;
        char digest[65];
        const char *cached = NULL;
        int cached_error = 0;
        char op_id[48];
        int rc, hit;
        if (json_get_str(params, "name", name, sizeof(name), 1, &err) < 0) {
            jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32602, "missing tool name");
            return 0;
        }
        tool = mcp_find_tool(name);
        if (!tool) {
            jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32602, "unknown tool");
            return 0;
        }
        {
            const jfield *a = json_get(params, "arguments");
            if (a && a->type != JV_OBJ) {
                jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32602, "arguments must be an object");
                return 0;
            }
            if (a) {
                a_obj = 1;
                a_raw = a->raw;
                a_len = a->rawlen;
            }
        }
        if (!id) {
            *out_len = 0;
            return 0;
        }
        mcp_host_profile = -1;
        mcp_host_signed_profile = -1;
        /* Transport envelope may also sit beside arguments. */
        {
            const jfield *envf = json_get(params, "_mcp");
            const char *e_raw = envf ? envf->raw : NULL;
            int e_len = envf ? envf->rawlen : 0;
            if (envf && envf->type != JV_OBJ) {
                jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32602, "_mcp must be an object");
                return 0;
            }
            memset(args, 0, sizeof(*args));
            if (a_obj && json_parse_object(a_raw, a_len, args, &err) < 0) {
                jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32602, err.message);
                return 0;
            }
            if (envf) {
                env = params;
                if (json_parse_object(e_raw, e_len, params, &err) < 0) {
                    jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32602, err.message);
                    return 0;
                }
            }
            {
                int32_t want = -1;
                int got_profile;
                got_profile = json_get_i32(env, "profile", &want, 0, &err);
                if (got_profile < 0) {
                    jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32602, err.message);
                    return 0;
                }
                if (got_profile > 0) {
                    mcp_host_signed_profile = want;
                    if (want < 0) want = 0;
                    if (want > plat_profile()) want = plat_profile();
                    mcp_host_profile = want;
                }
            }
        }
        {
            int audit_profile = mcp_host_profile >= 0 ? mcp_host_profile : plat_profile();
            static int rate_window_ms;
            static int rate_count;
            int now = plat_now_ms();
            if (now - rate_window_ms > 1000 || now < rate_window_ms) {
                rate_window_ms = now;
                rate_count = 0;
            }
            rate_count++;
            if (rate_count > 40) {
                if (!tool->read_only) mcp_audit(name, "rate", audit_profile);
                jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32000, "rate limited");
                return 0;
            }
        }
        {
            int audit_profile = mcp_host_profile >= 0 ? mcp_host_profile : plat_profile();
        mcp_digest_args(a_raw ? a_raw : "{}", a_raw ? a_len : 2, digest);
        if (json_get_str(env, "op_id", op_id, sizeof(op_id), 0, &err) < 0) {
            if (!tool->read_only) mcp_audit(name, "denied", audit_profile);
            tool_error(out, out_cap, out_len, id_raw, id_len, &err, &start);
            return 0;
        }
        if (!tool->read_only) {
            hit = nonce_lookup(op_id, tool->name, digest, &cached, &cached_error, &err);
            if (hit > 0) {
                mcp_audit(name, "replay", audit_profile);
                tool_replay(out, out_cap, out_len, id_raw, id_len, cached, cached_error);
                return 0;
            }
            if (hit < 0) {
                mcp_audit(name, "conflict", audit_profile);
                tool_error(out, out_cap, out_len, id_raw, id_len, &err, &start);
                return 0;
            }
        }
        if (mcp_reject_unknown_schema(tool, args, &err) < 0 ||
            mcp_policy_check(tool, args, env, digest, &err) < 0) {
            if (!tool->read_only) mcp_audit(name, "denied", audit_profile);
            tool_error(out, out_cap, out_len, id_raw, id_len, &err, &start);
            return 0;
        }
        if (!tool->read_only && nonce_reserve(op_id, &err) < 0) {
            mcp_audit(name, "denied", audit_profile);
            tool_error(out, out_cap, out_len, id_raw, id_len, &err, &start);
            return 0;
        }
        hit = nonce_lookup(op_id, tool->name, digest, &cached, &cached_error, &err);
        if (hit < 0) {
            if (!tool->read_only) mcp_audit(name, "conflict", audit_profile);
            tool_error(out, out_cap, out_len, id_raw, id_len, &err, &start);
            return 0;
        }
        if (hit > 0) {
            if (!tool->read_only) mcp_audit(name, "replay", audit_profile);
            tool_replay(out, out_cap, out_len, id_raw, id_len, cached, cached_error);
            return 0;
        }
        mcp_out_init(&body, payload, sizeof(payload));
        if (!tool->read_only) mcp_mutation_seq++;
        rc = mcp_dispatch_tool(name, args, a_raw ? a_raw : "{}", a_raw ? a_len : 2, &body, &err);
        if (rc < 0) {
            mcp_out_init(&body, payload, sizeof(payload));
            mcp_write_error(&body, &err);
        }
        if (body.err) {
            mcp_err_set(&err, "INTERNAL", "result exceeded output limit", 0, "unknown");
            rc = -1;
            end = tool_error(out, out_cap, out_len, id_raw, id_len, &err, &start);
        } else {
            end = tool_reply(out, out_cap, out_len, id_raw, id_len, rc < 0, &start);
            if (end < 0) {
                mcp_err_set(&err, "INTERNAL", "result exceeded output limit", 0, "unknown");
                rc = -1;
                end = tool_error(out, out_cap, out_len, id_raw, id_len, &err, &start);
            }
        }
        if (!tool->read_only) {
            mcp_audit(name, rc < 0 ? "error" : "ok", audit_profile);
            /* payload holds the body of the reply just sent, error or not. */
            (void)end;
            nonce_commit(op_id, tool->name, digest, payload, rc < 0);
        }
        return 0;
        }
    }
    if (!id) {
        *out_len = 0;
        return 0;
    }
    jsonrpc_error(out, out_cap, out_len, id_raw, id_len, -32601, "method not found");
    return 0;
}
