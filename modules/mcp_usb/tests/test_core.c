#include "../mcp.h"
#include "../mcp_priv.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern uint8_t host_ram[256];
extern void plat_host_reset_fs(void);
extern void plat_host_complete_start(int started);
extern int plat_host_plant_name(const char *native);
extern void plat_host_mark_oversize(const char *native);
extern int plat_host_live_allocs(void);
extern void plat_host_set_size(const char *native, uint32_t size);

static int fails;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL %s\n", msg);
        fails++;
    }
}

static int rpc(const char *in, char *out, int cap)
{
    int n = 0;
    mcp_jsonrpc(in, (int)strlen(in), out, cap, &n);
    return n;
}

static void test_json(void)
{
    jobject o;
    mcp_err err;
    expect(json_parse_object("{\"a\":1,\"b\":\"x\"}", 15, &o, &err) == 0, "parse object");
    expect(json_parse_object("{\"a\":1,\"a\":2}", 13, &o, &err) < 0, "duplicate keys");
    expect(json_parse_object("{\"a\":01}", 8, &o, &err) < 0, "leading zero");
    expect(json_parse_object("{\"a\":1.5}", 9, &o, &err) < 0, "float rejected");
    expect(json_utf8_ok("abc", 3) == 1, "utf8 ascii");
    {
        char out[32];
        mcp_out o;
        char bad[4];
        bad[0] = 'a';
        bad[1] = (char)0xff;
        bad[2] = 'b';
        bad[3] = 0;
        mcp_out_init(&o, out, (int)sizeof(out));
        mcp_put_json_str(&o, bad);
        expect(strcmp(out, "\"a?b\"") == 0, "invalid UTF-8 is replaced in a JSON string");
        mcp_out_init(&o, out, (int)sizeof(out));
        mcp_put_json_str(&o, "ok");
        expect(strcmp(out, "\"ok\"") == 0, "ASCII JSON strings stay unchanged");
    }
    {
        static char buf[2048];
        int k, n;
        /* Nested objects: duplicates are still caught, escaped spellings included. */
        expect(json_parse_object("{\"a\":{\"x\":1,\"y\":2}}", (int)strlen("{\"a\":{\"x\":1,\"y\":2}}"), &o, &err) == 0, "nested object ok");
        expect(json_parse_object("{\"a\":{\"x\":1,\"x\":2}}", (int)strlen("{\"a\":{\"x\":1,\"x\":2}}"), &o, &err) < 0, "nested duplicate key");
        expect(json_parse_object("{\"a\":{\"x\":1,\"\\u0078\":2}}", (int)strlen("{\"a\":{\"x\":1,\"\\u0078\":2}}"), &o, &err) < 0, "nested escaped duplicate key");
        /* Nesting limit: depth 16 below the top object parses, 17 does not. */
        n = sprintf(buf, "{\"a\":");
        for (k = 0; k < 16; k++) buf[n++] = '[';
        for (k = 0; k < 16; k++) buf[n++] = ']';
        buf[n++] = '}';
        expect(json_parse_object(buf, n, &o, &err) == 0, "nesting at limit");
        n = sprintf(buf, "{\"a\":");
        for (k = 0; k < 17; k++) buf[n++] = '[';
        for (k = 0; k < 17; k++) buf[n++] = ']';
        buf[n++] = '}';
        expect(json_parse_object(buf, n, &o, &err) < 0, "nesting past limit");
        /* Nested strings keep the 512-byte cap. */
        n = sprintf(buf, "{\"a\":[\"");
        memset(buf + n, 'z', 512); n += 512;
        n += sprintf(buf + n, "\"]}");
        expect(json_parse_object(buf, n, &o, &err) == 0, "nested string at cap");
        n = sprintf(buf, "{\"a\":[\"");
        memset(buf + n, 'z', 513); n += 513;
        n += sprintf(buf + n, "\"]}");
        expect(json_parse_object(buf, n, &o, &err) < 0, "nested string past cap");
        expect(json_parse_object("{\"a\":[\"abc}", (int)strlen("{\"a\":[\"abc}"), &o, &err) < 0, "nested unterminated string");
    }
}

static void test_schema_prop_exact(void)
{
    /* size_bytes listed before size: a prefix match would type-check size as integer. */
    struct mcp_tool_desc tool;
    jobject args;
    mcp_err err;
    const char *schema =
        "{\"type\":\"object\",\"properties\":{"
        "\"size_bytes\":{\"type\":\"integer\",\"minimum\":0},"
        "\"size\":{\"type\":\"string\",\"maxLength\":20}"
        "},\"additionalProperties\":false,\"required\":[\"size\"]}";
    const char *raw = "{\"size\":\"4\"}";
    memset(&tool, 0, sizeof(tool));
    tool.name = "schema_prefix_probe";
    tool.schema = schema;
    memset(&err, 0, sizeof(err));
    expect(json_parse_object(raw, (int)strlen(raw), &args, &err) == 0, "prefix probe args parse");
    expect(mcp_reject_unknown_schema(&tool, &args, &err) == 0,
           "schema property lookup must match exact keys, not prefixes");
}

extern int plat_host_dir_walks;
static void test_dir_etag_walk(void)
{
    char a[64], b[64], path[64];
    int i, start = 0, more = 0, walked = 0;
    uint32_t mix, size, mtime, attr;
    int isdir;
    const char *dir = "B:/ETAGDIR";
    plat_fs_mkdir(dir);
    for (i = 0; i < 40; i++) {
        snprintf(path, sizeof(path), "%s/F%02d.TXT", dir, i);
        expect(plat_fs_write_all(path, (const uint8_t *)path, (uint32_t)strlen(path)) == 0,
               "seed a directory larger than a page");
    }
    /* Reference digest from the old paginated traversal. */
    expect(plat_fs_stat(dir, &isdir, &size, &mtime, &attr) == 0 && isdir, "stat directory");
    mix = size ^ (mtime * 16777619u);
    for (i = 0; dir[i]; i++) mix = mix * 16777619u ^ (uint8_t)dir[i];
    do {
        char names[8][128];
        int dirs[8], j;
        uint32_t sizes[8], times[8];
        int n = plat_fs_list_page(dir, start, 8, names[0], 128, dirs, sizes, times, &more, &walked);
        if (n <= 0) break;
        for (i = 0; i < n; i++) {
            for (j = 0; names[i][j]; j++) mix = mix * 16777619u ^ (uint8_t)names[i][j];
            mix ^= sizes[i] * 131u ^ times[i] ^ (dirs[i] ? 0x80000000u : 0);
        }
        start += walked;
    } while (more);
    expect(start == 40, "pagination visits every child");
    plat_host_dir_walks = 0;
    mcp_etag_of_path(dir, a, sizeof(a));
    expect(plat_host_dir_walks == 1, "a directory etag uses one traversal");
    snprintf(b, sizeof(b), "e%u-%u-%u", size, mtime, mix ^ (uint32_t)start * 17u);
    expect(strcmp(a, b) == 0, "streamed digest matches paginated metadata");
    plat_fs_write_all(path, (const uint8_t *)"x", 1);
    mcp_etag_of_path(dir, b, sizeof(b));
    expect(strcmp(a, b) != 0, "a change beyond page one changes the directory etag");
}

static void test_schema_decode(void)
{
    char buf[MCP_SCHEMA_MAX];
    int i, ok = 1;
    for (i = 0; i < mcp_tool_count; i++) {
        int n = mcp_schema_expand(mcp_tools[i].schema, buf, sizeof(buf));
        const char *c;
        if (n <= 0 || strncmp(buf, "{\"type\":\"object\"", 16) != 0 || buf[n - 1] != '}') ok = 0;
        for (c = buf; *c; c++) if ((unsigned char)*c < 32) ok = 0;
    }
    expect(ok, "every compact tool schema decodes to plain JSON");
    expect(mcp_schema_expand("{\"type\":\"object\"}", buf, 8) < 0 && buf[0] == 0, "schema decode refuses a short buffer");
}

static void test_schema_pattern_and_item_len(void)
{
    char json[1024];
    char key[160];
    char req[320];
    int i;
    mcp_init();
    plat_host_reset_fs();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":40,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/README.TXT\",\"offset\":\"1x\"}}}", json, sizeof(json));
    expect(strstr(json, "does not match pattern") != NULL, "u64s offset must match the digit pattern");
    for (i = 0; i < 129; i++) key[i] = 'a';
    key[129] = 0;
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":41,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"%s\"]}}}", key);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "string exceeds maxLength") != NULL, "array item strings enforce maxLength");
}

static void test_path(void)
{
    char out[128];
    mcp_err err;
    expect(mcp_path_normalize("sd", "/DCIM/README.TXT", out, sizeof(out), &err) == 0, "normalize ok");
    expect(mcp_path_normalize("sd", "/../etc", out, sizeof(out), &err) < 0, "traversal");
    expect(mcp_path_normalize("sd", "A:/DCIM", out, sizeof(out), &err) < 0, "drive prefix");
    expect(mcp_path_normalize("sd", "/ml//settings/mcp.key/", out, sizeof(out), &err) < 0, "grant key stays private");
    expect(mcp_path_protected("/AUTOEXEC.BIN") == 1, "protected boot file");
    expect(mcp_path_protected("/ML") == 1 && mcp_path_protected("/ML/MODULES") == 1, "the ML tree is protected");
    expect(mcp_path_protected("/MCPJRN") == 1 && mcp_path_protected("/MCPJRN/J1") == 1, "journal records are protected");
    expect(mcp_path_protected("/MCPUPD") == 1 && mcp_path_protected("/MCPUPD/STATE") == 1, "update backups are protected");
    /* A trailing slash must not hide a trailing dot or space (FAT drops them). */
    expect(mcp_path_normalize("sd", "/ML/MODULES./", out, sizeof(out), &err) < 0, "trailing dot behind slash");
    expect(mcp_path_normalize("sd", "/ML/MODULES /", out, sizeof(out), &err) < 0, "trailing space behind slash");
    expect(mcp_path_normalize("sd", "/AUTOEXEC.BIN./", out, sizeof(out), &err) < 0, "boot file alias behind slash");
    expect(mcp_path_normalize("sd", "/ML/MODULE?", out, sizeof(out), &err) < 0, "wildcard rejected");
    expect(mcp_path_normalize("sd", "/ML/MODULES*", out, sizeof(out), &err) < 0, "star rejected");
    expect(mcp_path_normalize("sd", "/dcim//100canon/", out, sizeof(out), &err) == 0 &&
           strcmp(out, "/DCIM/100CANON") == 0, "slashes collapse and case folds");
    expect(mcp_path_normalize("sd", "/", out, sizeof(out), &err) == 0 && strcmp(out, "/") == 0, "root stays root");
    {
        char longp[140];
        int i;
        longp[0] = '/';
        for (i = 1; i < 127; i++) longp[i] = 'A';
        longp[127] = 0;
        expect(mcp_path_normalize("sd", longp, out, sizeof(out), &err) == 0, "a 127-character path is accepted");
        longp[127] = 'A';
        longp[128] = 0;
        expect(mcp_path_normalize("sd", longp, out, sizeof(out), &err) < 0, "a 128-character path is rejected");
    }
}

static void test_hello_and_info(void)
{
    uint8_t out[2048];
    uint32_t out_len = 0, rc = 0;
    /* Replies are built for MCP_JSON_MAX; a smaller buffer now yields an error, not a cut reply. */
    static char json[MCP_JSON_MAX + 1];
    mcp_init();
    plat_host_reset_fs();
    expect(mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc) == 0, "hello");
    expect(out_len > 10 && memcmp(out, "{\"magic\":\"MLMP\"", 14) == 0, "hello magic");
    expect(strstr((const char *)out, "\"camera_unix_time\":") != NULL, "hello reports camera wall clock for grants");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}", json, sizeof(json));
    expect(strstr(json, "\"result\"") != NULL, "ping");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\",\"params\":{}}", json, sizeof(json));
    expect(strstr(json, "camera_info") != NULL, "tools/list camera_info");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":21,\"method\":\"tools/list\",\"params\":{\"cursor\":\"999999999999\"}}", json, sizeof(json));
    expect(strstr(json, "cursor is too large") != NULL, "a huge tools list cursor is rejected");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":22,\"method\":\"tools/list\",\"params\":{\"limit\":0}}", json, sizeof(json));
    expect(strstr(json, "limit must be 1..32") != NULL, "tools/list rejects a zero limit");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":23,\"method\":\"tools/list\",\"params\":{\"limit\":\"8\"}}", json, sizeof(json));
    expect(strstr(json, "field must be int32") != NULL, "tools/list rejects a string limit");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_info\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "5D4") != NULL, "camera_info model");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"nope\"}", json, sizeof(json));
    expect(strstr(json, "-32601") != NULL, "method not found");
}

static void test_event_seq_cursor(void)
{
    uint8_t hello[2048];
    uint32_t out_len = 0, rc = 0;
    uint32_t base;
    int gap = 0;
    int i;
    int pushed;
    char json[8192];
    char req[320];
    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
    base = mcp_event_seq;
    mcp_event_push(1, "a");
    mcp_event_push(1, "b");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":30,\"method\":\"tools/call\",\"params\":{\"name\":\"events_poll\",\"arguments\":{\"cursor\":\"0\",\"limit\":32}}}", json, sizeof(json));
    expect(strstr(json, "\"text\":\"a\"") != NULL, "event a retained");
    expect(strstr(json, "\"text\":\"b\"") != NULL, "event b retained");
    expect(strstr(json, "\"overflow\":false") != NULL, "short event window has no gap");
    {
        mcp_out o;
        mcp_out_init(&o, req, sizeof(req));
        mcp_puts(&o, "{\"jsonrpc\":\"2.0\",\"id\":31,\"method\":\"tools/call\",\"params\":{\"name\":\"events_poll\",\"arguments\":{\"cursor\":\"");
        mcp_put_u32(&o, mcp_event_seq);
        mcp_puts(&o, "\",\"limit\":32}}}");
        rpc(req, json, sizeof(json));
        expect(strstr(json, "\"events\":[]") != NULL, "caught-up event cursor is empty");
    }
    mcp_event_push(1, "c");
    {
        mcp_out o;
        mcp_out_init(&o, req, sizeof(req));
        mcp_puts(&o, "{\"jsonrpc\":\"2.0\",\"id\":32,\"method\":\"tools/call\",\"params\":{\"name\":\"events_poll\",\"arguments\":{\"cursor\":\"");
        mcp_put_u32(&o, mcp_event_seq - 1);
        mcp_puts(&o, "\",\"limit\":32}}}");
        rpc(req, json, sizeof(json));
        expect(strstr(json, "\"text\":\"c\"") != NULL, "event after the cursor is delivered");
        expect(strstr(json, "\"text\":\"a\"") == NULL, "event before the cursor is not repeated");
    }
    for (i = 0; i < MCP_EVENTS + 3; i++) mcp_event_push(1, "z");
    pushed = 3 + MCP_EVENTS + 3;
    expect(mcp_event_first(base, &gap) >= 0, "events remain after the ring fills");
    expect(gap == 1, "dropped event sequences are a gap");
    expect(mcp_events[mcp_event_head].seq == base + 1 + (uint32_t)(pushed - MCP_EVENTS), "oldest sequence follows the drops");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":33,\"method\":\"tools/call\",\"params\":{\"name\":\"events_poll\",\"arguments\":{\"cursor\":\"4000000000\",\"limit\":32}}}", json, sizeof(json));
    expect(strstr(json, "\"events\":[]") != NULL, "a future event cursor does not replay the ring");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":34,\"method\":\"tools/call\",\"params\":{\"name\":\"events_poll\",\"arguments\":{\"cursor\":\"999999999999\"}}}", json, sizeof(json));
    expect(strstr(json, "OUT_OF_RANGE") != NULL, "an overflowing event cursor is rejected");
    {
        static uint8_t big[MCP_FRAME_HEADER + 2048 + 1];
        char text[80];
        const char *p;
        int seqs = 0;
        memset(text, '"', sizeof(text) - 1);
        text[sizeof(text) - 1] = 0;
        for (i = 0; i < MCP_EVENTS; i++) mcp_event_push(1, text);
        expect(mcp_wire(MCP_SUB_POLL_EVENTS, mcp_event_seq - 32, 32, 0, 0, NULL, 0, big, MCP_FRAME_HEADER + 2048,
                        &out_len, &rc) == 0 && rc == PTP_RC_OK, "an oversized event poll still answers");
        big[out_len] = 0;
        for (p = (const char *)big + MCP_FRAME_HEADER; (p = strstr(p, "\"seq\":")) != NULL; p++) seqs++;
        expect(seqs > 0 && seqs < 32, "an oversized event poll returns the events that fit");
        expect(mcp_event_overflow == 0, "a delivered poll clears the overflow flag");
    }
}

static void test_fs_and_policy(void)
{
    char json[8192];
    rpc("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_volumes\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"sd\"") != NULL, "fs_volumes");
    expect(strstr(json, "\"max_create_bytes\":\"67108864\"") != NULL, "fs create limit");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM\"}}}", json, sizeof(json));
    expect(strstr(json, "README.TXT") != NULL, "fs_list");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_stat\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/README.TXT\"}}}", json, sizeof(json));
    expect(strstr(json, "etag") != NULL, "fs_stat");
    plat_fs_mkdir("B:/ML/SETTINGS");
    plat_fs_write_all("B:" MCP_GRANT_KEY_PATH, (const uint8_t *)"fixture", 7);
    plat_fs_write_all("B:/ML/SETTINGS/OTHER.CFG", (const uint8_t *)"visible", 7);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":91,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/ML/SETTINGS\"}}}", json, sizeof(json));
    expect(strstr(json, "OTHER.CFG") && !strstr(json, "MCP.KEY"), "settings list omits key");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":91,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/ml/settings/mcp.key\"}}}", json, sizeof(json));
    expect(strstr(json, "PERMISSION_DENIED") != NULL, "key file unavailable through MCP");
    plat_fs_remove("B:" MCP_GRANT_KEY_PATH);
    plat_fs_remove("B:/ML/SETTINGS/OTHER.CFG");
    plat_set_writes_unlocked(0);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/TMP\"},\"_mcp\":{\"op_id\":\"op1\"}}}", json, sizeof(json));
    expect(strstr(json, "PERMISSION_DENIED") != NULL, "writes locked");
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/TMP\"},\"_mcp\":{\"op_id\":\"op2\"}}}", json, sizeof(json));
    expect(strstr(json, "created") != NULL || strstr(json, "TMP") != NULL, "fs_mkdir");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":10,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_stat\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/README.TXT\"},\"_mcp\":{\"op_id\":\"op2\"}}}", json, sizeof(json));
    expect(strstr(json, "etag") && !strstr(json, "CONFLICT"), "read-only tool ignores a mutation's op_id");
}

static uint32_t test_grant_counter = 1;

static void make_grant(const char *op_id, const char *tool, const char *args, char out[96])
{
    char digest[65];
    char msg[320];
    uint8_t mac[32];
    mcp_out o;
    int i;
    static const char *hex = "0123456789abcdef";
    uint32_t expiry = plat_unix_time() + 60u;
    uint32_t counter = test_grant_counter++;
    sha256_hex((const uint8_t *)args, (uint32_t)strlen(args), digest);
    mcp_out_init(&o, msg, sizeof(msg));
    mcp_puts(&o, mcp_boot_id);
    mcp_putc(&o, '|');
    mcp_puts(&o, mcp_lease_id);
    mcp_putc(&o, '|');
    mcp_puts(&o, op_id);
    mcp_putc(&o, '|');
    mcp_puts(&o, tool);
    mcp_putc(&o, '|');
    mcp_puts(&o, digest);
    mcp_putc(&o, '|');
    mcp_put_u32(&o, mcp_lease_challenge);
    mcp_putc(&o, '|');
    mcp_put_i32(&o, plat_profile());
    mcp_putc(&o, '|');
    mcp_put_u32(&o, expiry);
    mcp_putc(&o, '|');
    mcp_put_u32(&o, counter);
    hmac_sha256(mcp_session_key(), 32, (const uint8_t *)msg, (uint32_t)o.len, mac);
    for (i = 0; i < 32; i++) {
        out[i * 2] = hex[mac[i] >> 4];
        out[i * 2 + 1] = hex[mac[i] & 15];
    }
    out[64] = 0;
    {
        mcp_out g;
        mcp_out_init(&g, out + 64, 32);
        mcp_putc(&g, ':');
        mcp_put_u32(&g, expiry);
        mcp_putc(&g, ':');
        mcp_put_u32(&g, counter);
    }
}

static void test_ram(void)
{
    char json[8192];
    char grant[96];
    char req[512];
    const char *args = "{\"size\":32,\"zero\":true}";
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    make_grant("ram1", "ram_alloc", args, grant);
    snprintf(req, sizeof(req),
             "{\"jsonrpc\":\"2.0\",\"id\":10,\"method\":\"tools/call\",\"params\":{\"name\":\"ram_alloc\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"ram1\",\"grant\":\"%s\"}}}",
             args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "ram-") != NULL, "ram_alloc");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":11,\"method\":\"tools/call\",\"params\":{\"name\":\"ram_list\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "objects") != NULL, "ram_list");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":12,\"method\":\"tools/call\",\"params\":{\"name\":\"diag_logs\",\"arguments\":{\"limit\":32}}}", json, sizeof(json));
    expect(strstr(json, "ram_alloc ok") != NULL, "audit log records mutation outcome and tool");
    expect(strstr(json, " p=") != NULL, "audit log records approved profile scope");
}

static void ui_call(const char *tool, const char *args, char *json, int cap)
{
    static int n;
    char req[512], op[16], grant[128];
    snprintf(op, sizeof(op), "ui%d", ++n);
    make_grant(op, tool, args, grant);
    snprintf(req, sizeof(req),
             "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"%s\",\"grant\":\"%s\"}}}",
             tool, args, op, grant);
    rpc(req, json, cap);
}

static void test_raw_standby(void)
{
    char json[8192];
    plat_set_writes_unlocked(1);
    plat_set_profile(1);
    mcp_host_failpoint = 40;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_state\",\"arguments\":{}}}", json, sizeof(json));
    expect(mcp_host_failpoint == 40, "reading leaves the standby alone");
    plat_set_profile(0);
    ui_call("video_standby_end", "{}", json, sizeof(json));
    expect(mcp_host_failpoint == 40, "read only access leaves the standby alone");
    plat_set_profile(1);
    ui_call("camera_mode_set", "{\"mode\":\"photo\"}", json, sizeof(json));
    expect(strstr(json, "RAW standby is ending") != NULL && strstr(json, "BUSY") != NULL, "a change ends the standby");
    ui_call("camera_mode_set", "{\"mode\":\"photo\"}", json, sizeof(json));
    expect(strstr(json, "RAW standby is ending") != NULL, "still ending");
    ui_call("camera_mode_set", "{\"mode\":\"photo\"}", json, sizeof(json));
    expect(strstr(json, "isError\":true") == NULL, "then the change goes through");
    ui_call("video_standby_end", "{}", json, sizeof(json));
    expect(strstr(json, "\"standby\":false") != NULL, "standby ended");
}

static void test_ui(void)
{
    char json[8192], args[64];
    const char *hash;
    plat_set_writes_unlocked(1);
    plat_set_profile(1);
    ui_call("ui_key", "{\"key\":\"menu\"}", json, sizeof(json));
    expect(strstr(json, "isError\":true") != NULL, "buttons need the DELETE level");
    plat_set_profile(2);
    ui_call("ui_key", "{\"key\":\"menu\"}", json, sizeof(json));
    expect(strstr(json, "canon") != NULL, "menu opens");
    ui_call("ui_key", "{\"key\":\"dial_right\",\"count\":3}", json, sizeof(json));
    expect(strstr(json, "tab\\\":4") != NULL || strstr(json, "\"tab\":4") != NULL, "count repeats the button");
    ui_call("ui_key", "{\"key\":\"dial_right\",\"count\":21}", json, sizeof(json));
    expect(strstr(json, "isError\":true") != NULL, "too many presses");
    ui_call("ui_key", "{\"key\":\"shutter\"}", json, sizeof(json));
    expect(strstr(json, "isError\":true") != NULL, "no such button");
    ui_call("ui_tap", "{\"x\":720,\"y\":10}", json, sizeof(json));
    expect(strstr(json, "isError\":true") != NULL, "a tap outside the screen");
    ui_call("ui_screen", "{}", json, sizeof(json));
    expect(strstr(json, "bulk_handle") != NULL, "screen picture");
    hash = strstr(json, "\"hash\":\"");
    expect(hash != NULL, "screen hash");
    if (hash) {
        snprintf(args, sizeof(args), "{\"have\":\"%.8s\"}", hash + 8);
        ui_call("ui_screen", args, json, sizeof(json));
        expect(strstr(json, "\"unchanged\":true") != NULL, "same screen is not sent again");
        ui_call("ui_tap", "{\"x\":100,\"y\":300}", json, sizeof(json));
        ui_call("ui_screen", args, json, sizeof(json));
        expect(strstr(json, "\"unchanged\":false") != NULL, "changed screen is sent");
    }
    ui_call("ui_key", "{\"key\":\"menu\"}", json, sizeof(json));
    expect(strstr(json, "none") != NULL, "menu closes");
    mcp_ui_drop_shot();
}

static void test_unavailable(void)
{
    char json[8192];
    const char *p;
    const char *end;
    plat_set_profile(0);
    plat_set_writes_unlocked(0);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":12,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_restart\",\"arguments\":{},\"_mcp\":{\"op_id\":\"rst1\",\"grant\":\"00\"}}}", json, sizeof(json));
    expect(strstr(json, "APPROVAL_REQUIRED") != NULL || strstr(json, "PERMISSION_DENIED") != NULL || strstr(json, "isError") != NULL, "restart requires a real grant");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":13,\"method\":\"tools/call\",\"params\":{\"name\":\"artifact_info\",\"arguments\":{\"artifact_id\":\"art-1-1\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL && strstr(json, "\"host\":true") == NULL, "the camera does not invent an artifact record");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":14,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_capabilities\",\"arguments\":{\"cursor\":\"122\",\"limit\":4}}}", json, sizeof(json));
    p = strstr(json, "\"name\":\"camera_restart\"");
    expect(p != NULL, "capabilities lists camera_restart");
    end = p ? strstr(p, "}") : NULL;
    expect(p && end && strstr(p, "\"available_now\":false") != NULL && strstr(p, "\"available_now\":false") < end, "capabilities marks restart unavailable without writes unlock");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":15,\"method\":\"tools/call\",\"params\":{\"name\":\"ram_execute\",\"arguments\":{\"object_id\":\"ram-1-1\",\"entry_offset\":0},\"_mcp\":{\"op_id\":\"rex1\",\"grant\":\"00\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL || strstr(json, "isError") != NULL, "ram_execute stays unavailable");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":16,\"method\":\"tools/call\",\"params\":{\"name\":\"sidechannel_info\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "mcp_json_frames\":false") != NULL, "sidechannel refuses MCP JSON frames");
    {
        char grant[96];
        char req[512];
        const char *args = "{}";
        plat_set_writes_unlocked(1);
        plat_set_profile(2);
        make_grant("rst2", "camera_restart", args, grant);
        snprintf(req, sizeof(req),
                 "{\"jsonrpc\":\"2.0\",\"id\":17,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_restart\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rst2\",\"grant\":\"%s\"}}}",
                 args, grant);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "\"accepted\":true") != NULL, "host restart is accepted with a grant");
    }
    rpc("{\"jsonrpc\":\"2.0\",\"id\":18,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_read\",\"arguments\":{\"ids\":[\"efic_temp_raw\",\"efic_temp_c\",\"camera_temp_c\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"unit\":\"raw\"") != NULL, "EFIC raw temperature is readable");
    expect(strstr(json, "\"unit\":\"C\"") != NULL, "Celsius channels are listed even when estimated");
}

static int grab_etag(const char *logical, char *etag, int cap)
{
    char json[1024];
    char req[256];
    const char *p;
    const char *end;
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":401,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_stat\",\"arguments\":{\"volume\":\"sd\",\"path\":\"%s\"}}}", logical);
    rpc(req, json, sizeof(json));
    p = strstr(json, "\"etag\":\"");
    if (!p) return -1;
    p += 8;
    end = strchr(p, '"');
    if (!end || (int)(end - p) >= cap) return -1;
    memcpy(etag, p, (size_t)(end - p));
    etag[end - p] = 0;
    return 0;
}

static void test_lens_and_style(void)
{
    char json[2048];
    rpc("{\"jsonrpc\":\"2.0\",\"id\":420,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_read\",\"arguments\":{\"ids\":[\"focal_length_mm\",\"focus_distance_cm\",\"shutter_count\",\"shutter_count_lv\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":50") != NULL, "focal length sample");
    expect(strstr(json, "\"value\":150") != NULL, "focus distance sample");
    {
        int shut = 0;
        char mark[32];
        plat_shutter_count(&shut);
        snprintf(mark, sizeof(mark), "\"value\":%d", shut);
        expect(strstr(json, mark) != NULL, "shutter count sample");
    }
    expect(strstr(json, "\"value\":1200") != NULL, "live view shutter count sample");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":4201,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_read\",\"arguments\":{\"ids\":[\"remaining_shots\",\"shooting_card_free_bytes\"]}}}", json, sizeof(json));
    {
        int left = 0;
        char mark[32];
        plat_remaining_shots(&left);
        snprintf(mark, sizeof(mark), "\"value\":%d", left);
        expect(strstr(json, mark) != NULL, "remaining shots");
    }
    {
        uint64_t freeb = 0;
        char mark[48];
        plat_shooting_free(&freeb);
        snprintf(mark, sizeof(mark), "\"%llu\"", (unsigned long long)freeb);
        expect(strstr(json, mark) != NULL, "shooting card free bytes");
    }
    rpc("{\"jsonrpc\":\"2.0\",\"id\":421,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"picture_style\",\"picture_style_contrast\"]}}}", json, sizeof(json));
    expect(strstr(json, "Standard") != NULL, "picture style name");
    expect(strstr(json, "\"value\":\"0\"") != NULL, "picture style contrast");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":422,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"picture_style_contrast\",\"value\":\"1\"},\"_mcp\":{\"op_id\":\"ps1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"1\"") != NULL && strstr(json, "confirmed") != NULL, "picture style contrast is confirmed");
    {
        /* movie: 0 photo through the viewfinder, 1 movie Live View. */
        static const struct { const char *key, *value; int movie, ok; } cases[] = {
            {"picture_style_contrast", "5", 0, 0}, {"picture_style_contrast", "0", 0, 1},
            {"picture_style_sharpness", "7", 0, 1}, {"picture_style_sharpness", "8", 0, 0},
            {"picture_style_sharpness", "-1", 0, 0}, {"picture_style_sharpness", "3", 0, 1},
            {"picture_style_saturation", "-4", 0, 1}, {"picture_style_saturation", "0", 0, 1},
            {"picture_style_color_tone", "-5", 0, 0}, {"picture_style", "Fine Detail", 0, 1},
            {"picture_style", "FineDetail", 0, 0}, {"picture_style", "standard", 0, 0},
            {"picture_style", "Monochrome", 0, 1}, {"picture_style_saturation", "1", 0, 0},
            {"picture_style_color_tone", "1", 0, 0}, {"picture_style", "Standard", 0, 1},
            {"drive", "17", 0, 1}, {"drive", "1", 0, 0}, {"drive", "0", 0, 1},
            {"af_mode", "2", 0, 1}, {"af_mode", "3", 0, 0}, {"af_mode", "1", 1, 0}, {"af_mode", "0", 0, 1},
            {"metering", "2", 0, 0}, {"metering", "5", 0, 1}, {"metering", "3", 0, 1},
            {"exposure_simulation", "2", 0, 0}, {"exposure_simulation", "3", 0, 1},
            {"exposure_simulation", "1", 1, 0}, {"exposure_simulation", "0", 0, 1},
            {"exposure_compensation", "-21", 0, 1}, {"exposure_compensation", "-40", 0, 1},
            {"exposure_compensation", "48", 0, 0}, {"exposure_compensation", "2", 0, 0},
            {"exposure_compensation", "32", 1, 0}, {"exposure_compensation", "24", 1, 1},
            {"exposure_compensation", "0", 1, 1},
            {"movie_audio", "off", 0, 0}, {"movie_audio", "off", 1, 1}, {"movie_audio", "auto", 1, 0},
            {"movie_audio", "on", 1, 1}
        };
        int i, tick;
        for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
            char req[512], label[96], mark[64];
            if (i % 16 == 0) for (tick = 0; tick < 1001; tick++) plat_now_ms(); /* stay under 40 calls a second */
            if (cases[i].movie) { plat_mode_set("video"); plat_lv_enable(); }
            else { plat_lv_disable(); plat_mode_set("photo"); }
            snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"%s\",\"value\":\"%s\"},\"_mcp\":{\"op_id\":\"pset%d\"}}}",
                     4220 + i, cases[i].key, cases[i].value, i);
            rpc(req, json, sizeof(json));
            snprintf(mark, sizeof(mark), "\"observed\":\"%s\"", cases[i].value);
            snprintf(label, sizeof(label), "%s %s in %s is %s", cases[i].key, cases[i].value,
                     cases[i].movie ? "movie" : "photo", cases[i].ok ? "confirmed" : "refused");
            expect(cases[i].ok ? strstr(json, mark) != NULL && strstr(json, "confirmed") != NULL
                               : strstr(json, "UNSUPPORTED") != NULL, label);
        }
        plat_lv_disable(); plat_mode_set("photo");
    }
    rpc("{\"jsonrpc\":\"2.0\",\"id\":4219,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"picture_style\",\"picture_style_contrast\",\"picture_style_sharpness\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"Standard\"") && strstr(json, "\"value\":\"0\"") && strstr(json, "\"value\":\"3\""),
           "picture style sliders are restored");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":423,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"wb_mode\",\"value\":\"cloudy\"},\"_mcp\":{\"op_id\":\"wb1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"cloudy\"") != NULL, "white balance mode readback");
    expect(strstr(json, "confirmed") != NULL, "white balance mode confirmed");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":424,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"wb_shift_gm\",\"value\":\"-2\"},\"_mcp\":{\"op_id\":\"wb2\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"-2\"") != NULL, "green magenta shift readback");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":425,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"wb_shift_ba\",\"value\":\"12\"},\"_mcp\":{\"op_id\":\"wb3\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL, "blue amber shift rejects an out of range value");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":426,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"image_quality\",\"movie_audio\",\"file_destination\",\"exposure_simulation\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"raw\"") != NULL, "image quality");
    expect(strstr(json, "\"value\":\"on\"") != NULL, "movie audio state");
    expect(strstr(json, "\"value\":\"sd\"") != NULL, "shooting card");
    expect(strstr(json, "\"value\":\"0\"") != NULL, "exposure simulation raw value");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":427,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_audio\",\"value\":\"on\"},\"_mcp\":{\"op_id\":\"iq1\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL, "movie audio is written only in movie mode");
}

static void test_no_space(void)
{
    char json[1024];
    int tick;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    plat_test_set_free(0);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":450,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/NOSPACE\"},\"_mcp\":{\"op_id\":\"nosp\"}}}", json, sizeof(json));
    expect(strstr(json, "NO_SPACE") != NULL, "mkdir reports no space");
    expect(!plat_fs_exists("B:/NOSPACE"), "mkdir does not create a directory when the card is full");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":451,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/FULL.BIN\",\"mode\":\"create\",\"size\":\"100\"},\"_mcp\":{\"op_id\":\"nosp2\"}}}", json, sizeof(json));
    expect(strstr(json, "NO_SPACE") != NULL, "upload begin reports no space");
    expect(!plat_fs_exists("B:/DCIM/FULL.BIN"), "upload begin does not create the destination when the card is full");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":452,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_copy\",\"arguments\":{\"src_volume\":\"sd\",\"src_path\":\"/DCIM/README.TXT\",\"dst_volume\":\"sd\",\"dst_path\":\"/DCIM/COPYFULL.TXT\"},\"_mcp\":{\"op_id\":\"nosp3\"}}}", json, sizeof(json));
    expect(strstr(json, "NO_SPACE") != NULL, "copy reports no space");
    expect(!plat_fs_exists("B:/DCIM/COPYFULL.TXT"), "copy does not create a destination when the card is full");
    plat_test_set_free(~(uint64_t)0);
}

static void test_ml_batch_rollback(void)
{
    char json[2048];
    int value = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":440,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_set_many\",\"arguments\":{\"changes\":[{\"key\":\"module.console\",\"value\":1},{\"key\":\"no.such\",\"value\":1},{\"key\":\"card.test\",\"value\":0}]},\"_mcp\":{\"op_id\":\"mlb1\"}}}", json, sizeof(json));
    expect(strstr(json, "PARTIAL") != NULL, "ML batch failure is partial");
    expect(strstr(json, "\"rolled_back\":true") != NULL, "ML batch restores earlier settings");
    expect(strstr(json, "skipped") != NULL, "ML batch does not continue after rollback");
    expect(plat_ml_setting_get("module.console", &value) == 0 && value == 0, "module.console is back to its previous value");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":441,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_set_many\",\"arguments\":{\"changes\":[{\"key\":\"module.console\",\"value\":1}]},\"_mcp\":{\"op_id\":\"mlb2\"}}}", json, sizeof(json));
    expect(strstr(json, "\"status\":\"applied\"") != NULL, "ML batch applies a known setting");
    expect(plat_ml_setting_get("module.console", &value) == 0 && value == 1, "module.console keeps the applied value");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":442,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_set_many\",\"arguments\":{\"changes\":[{\"key\":\"module.console\",\"value\":0},{\"key\":\"module.console.with.a.name.that.exceeds.the.buffer\",\"value\":1}]},\"_mcp\":{\"op_id\":\"mlb3\"}}}", json, sizeof(json));
    expect(strstr(json, "setting key does not fit") != NULL || strstr(json, "string exceeds maxLength") != NULL, "a too-long ML setting key is rejected");
    expect(plat_ml_setting_get("module.console", &value) == 0 && value == 1, "a too-long ML key does not leave the earlier change");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":443,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_get\",\"arguments\":{\"keys\":[\"module.console.with.a.name.that.exceeds.the.buffer\"]}}}", json, sizeof(json));
    expect((strstr(json, "setting key does not fit") != NULL || strstr(json, "string exceeds maxLength") != NULL) && strstr(json, "\"value\"") == NULL, "a too-long ML get key is not looked up");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":444,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_set\",\"arguments\":{\"key\":\"mcp.writes\",\"value\":1},\"_mcp\":{\"op_id\":\"mlpol1\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL, "the MCP write unlock is not an ML setting");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":445,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_set_many\",\"arguments\":{\"changes\":[{\"key\":\"mcp.profile\",\"value\":4}]},\"_mcp\":{\"op_id\":\"mlpol2\"}}}", json, sizeof(json));
    expect(strstr(json, "\"status\":\"applied\"") == NULL, "the MCP profile is not settable in a batch");
}

static void test_faults(void)
{
    extern int fake_asserts, fake_crashes;
    static const char *const files[] = {"B:/CRASH00.LOG", "B:/ASSERT01.LOG", "B:/OTHER.LOG", "B:/CRASHme.LOG"};
    char json[8192];
    const char *status = "{\"jsonrpc\":\"2.0\",\"id\":901,\"method\":\"tools/call\",\"params\":{\"name\":\"diag_status\",\"arguments\":{}}}";
    const char *logs = "{\"jsonrpc\":\"2.0\",\"id\":902,\"method\":\"tools/call\",\"params\":{\"name\":\"diag_logs\",\"arguments\":{\"limit\":1}}}";
    unsigned i;
    rpc(status, json, sizeof(json));
    expect(strstr(json, "\"canon_assert_count\":null,\"ml_fatal_count\":0") != NULL, "assert count is unknown without rawusb");
    fake_asserts = 2; fake_crashes = 1;
    rpc(status, json, sizeof(json));
    expect(strstr(json, "\"canon_assert_count\":2,\"ml_fatal_count\":1") != NULL, "assert and crash counts are reported");
    fake_asserts = -1; fake_crashes = 0;
    rpc(logs, json, sizeof(json));
    expect(strstr(json, "\"crash_logs\":[],\"crash_log_count\":0") != NULL, "no crash logs");
    for (i = 0; i < sizeof(files)/sizeof(files[0]); i++) plat_fs_create(files[i], 1);
    mcp_capture_busy = 1;
    plat_host_dir_walks = 0;
    rpc(logs, json, sizeof(json));
    expect(!plat_host_dir_walks && strstr(json, "\"crash_logs\":null"), "skip crash logs during capture");
    mcp_capture_busy = 0;
    rpc(logs, json, sizeof(json));
    expect(strstr(json, "CRASH00.LOG") && strstr(json, "ASSERT01.LOG") && !strstr(json, "OTHER.LOG") &&
           strstr(json, "\"crash_log_count\":2"), "crash logs are named");
    for (i = 0; i < sizeof(files)/sizeof(files[0]); i++) plat_fs_remove(files[i]);
}

extern mcp_menu_item host_menu[];
extern const int host_menu_n;
extern int host_menu_drawn, fake_recording;

static void test_menu_list_and_rules(void)
{
    static const struct { const char *menu, *entry, *want; int value; } sets[] = {
        {"Overlay", "Peak threshold", "\"value\":20", 20},
        {"Expo", "Marked", "\"value\":4", 4},
        {"RAW video", "Frame rate", "\"value\":1", 1},
        {"RAW video", "1080p format", "\"value\":6", 6},
        {"RAW video", "1080p format", "outside the range", 5},
        {"RAW video", "Frame rate", "outside the range", 2},
        {"Film simulation", "Stock", "\"value\":3", 3},
        /* One RAW recorder at a time; turning one off is always allowed. */
        {"Movie", "RAW video", "\"value\":1", 1},
        {"RAW video", "4K on two cards", "other RAW recorder", 1},
        {"Movie", "Two-card RAW", "other RAW recorder", 1},
        {"RAW video", "4K on two cards", "\"value\":0", 0},
        {"Movie", "RAW video", "\"value\":0", 0},
        {"RAW video", "4K on two cards", "\"value\":1", 1},
        {"Movie", "RAW video", "other RAW recorder", 1},
        {"RAW video", "4K on two cards", "\"value\":0", 0},
        {"Movie", "RAW video", "\"value\":1", 1},
        {"Overlay", "Peak threshold", "outside the range", 256},
        {"Overlay", "Peak threshold", "outside the range", 0},
        {"Prefs", "Format card", "starts an action", 1},
        {"Card settings", "Preferred card", "stored Canon setting", 1},
        {"Expo", "ISO", "its own function", 1},
        {"Expo", "Closed", "does not allow", 1},
        {"Expo", "Twice", "same names", 1},
        {"Expo", "Hidden", "hidden", 1},
        {"Debug", "Task list", "shows information", 1},
        {"Modules debug", "Disable all modules", "modules have their own tools", 1},
        {"Modules debug", "Load modules after crash", "\"value\":1", 1},      /* marked by the core */
        {"MCP", "MCP USB writes", "only on the camera", 4},
        {"MCP", "MCP confirm each", "only on the camera", 0},   /* marked, and still refused */
        {"mcp", "MCP USB writes", "NOT_FOUND", 4},
        {"MCP", "mcp usb writes", "NOT_FOUND", 4},
        {"MCP ", "MCP USB writes", "NOT_FOUND", 4},
        {" MCP", "MCP USB writes", "NOT_FOUND", 4},
        {"MCP", "MCP USB writes ", "NOT_FOUND", 4},
        {"Prefs/MCP", "MCP USB writes", "NOT_FOUND", 4},
        {"MCP", "MCP/MCP USB writes", "NOT_FOUND", 4},
        {"", "MCP USB writes", "", 4},
    };
    static char json[2 * MCP_JSON_MAX], req[512];
    mcp_menu_item keep[32];
    int seen[32] = {0}, i, at = 0, pages = 0, found = 0;
    memcpy(keep, host_menu, (size_t)host_menu_n * sizeof(keep[0]));
    for (i = 0; i < (int)(sizeof(sets) / sizeof(sets[0])); i++) {
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":901,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_menu_set\",\"arguments\":"
                 "{\"menu\":\"%s\",\"entry\":\"%s\",\"value\":%d},\"_mcp\":{\"op_id\":\"ms%d\"}}}", sets[i].menu, sets[i].entry, sets[i].value, i);
        rpc(req, json, sizeof(json));
        if (sets[i].want[0]) expect(strstr(json, sets[i].want) != NULL, sets[i].entry);
        else expect(strstr(json, "\"ok\":true") == NULL, "an empty menu name is refused");
    }
    for (i = 0; i < 1001; i++) plat_now_ms();    /* stay under 40 calls a second */
    fake_recording = 1;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":906,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_menu_set\",\"arguments\":"
        "{\"menu\":\"Overlay\",\"entry\":\"Peak threshold\",\"value\":30},\"_mcp\":{\"op_id\":\"msrec\"}}}", json, sizeof(json));
    expect(strstr(json, "NOT_AVAILABLE_IN_STATE") != NULL, "no menu change while recording");
    fake_recording = 0;
    for (i = 0; i < host_menu_n; i++)
        if (host_menu[i].own) expect(host_menu[i].value == keep[i].value, "no name reaches the MCP menu");
    /* Every entry comes once over pages of any size, and nothing draws. */
    host_menu_drawn = 0;
    for (;;) {
        char *p, *q;
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":902,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_menu_list\",\"arguments\":"
                 "{\"cursor\":\"%d\",\"limit\":5}}}", at);
        rpc(req, json, sizeof(json));
        p = strstr(json, "\"structuredContent\":");
        expect(p != NULL && ++pages < 9, "a page of the menu");
        if (!p || pages >= 9) break;
        for (i = 0, q = p; (q = strstr(q, "\"writable\":")); q++) i++;
        found += i;
        for (i = 0; i < host_menu_n; i++) {
            char want[64];
            snprintf(want, sizeof(want), "\"entry\":\"%s\",\"value\"", host_menu[i].name);
            if (strstr(p, want)) seen[i]++;
        }
        q = strstr(p, "\"next_cursor\":\"");
        if (!q) break;
        expect(atoi(q + 15) > at, "the cursor moves on");
        at = atoi(q + 15);
    }
    expect(found == host_menu_n && pages == 5, "each entry is listed once");
    for (i = 0; i < host_menu_n; i++) expect(seen[i] >= 1, host_menu[i].name);
    expect(host_menu_drawn == 1, "only the text of a numeric entry was asked from its module");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":903,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_menu_list\",\"arguments\":{\"menu\":\"Card settings\"}}}", json, sizeof(json));
    expect(strstr(json, "\"choices\":[\"OFF\",\"CF\",\"SD\"]") && strstr(json, "\"total\":1") && strstr(json, "\"text\":\"OFF\"") &&
           strstr(json, "\"why\":\"changes a stored"), "one submenu with its choices");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":904,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_menu_list\",\"arguments\":{\"menu\":\"Nope\"}}}", json, sizeof(json));
    expect(strstr(json, "NOT_FOUND") != NULL, "an unknown menu is reported");
    /* Long choice lists end a page early instead of overflowing the reply. */
    {
        static const char *many[32];
        for (i = 0; i < 32; i++) many[i] = "\"a rather long choice of 34 letters";
        for (i = 0; i < host_menu_n; i++) { host_menu[i].number = 1; host_menu[i].min = 0; host_menu[i].max = 31; host_menu[i].value = 0; host_menu[i].choices = many; }
        rpc("{\"jsonrpc\":\"2.0\",\"id\":905,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_menu_list\",\"arguments\":{\"limit\":32}}}", json, MCP_JSON_MAX);
        expect(strstr(json, "\"ok\":true") && strstr(json, "\"next_cursor\":\"") && strlen(json) < MCP_JSON_MAX - 64, "long choices make a shorter page");
    }
    memcpy(host_menu, keep, (size_t)host_menu_n * sizeof(keep[0]));
    for (i = 0; i < 1001; i++) plat_now_ms();    /* a fresh rate window for the next test */
}

static void test_menu_and_afma(void)
{
    char json[2048], req[768], grant[128];
    const char *args = "{\"mode\":2,\"wide\":-5,\"tele\":7,\"all\":0}";
    const char *go = "{\"action\":\"start\"}", *stop = "{\"action\":\"cancel\"}";
#define CALL(tool, a, env) (snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":900,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":%s%s}}", tool, a, env), rpc(req, json, sizeof(json)))
#define GRANTED(tool, a, op) do { char e[256]; make_grant(op, tool, a, grant); \
    snprintf(e, sizeof(e), ",\"_mcp\":{\"op_id\":\"%s\",\"grant\":\"%s\"}", op, grant); CALL(tool, a, e); } while (0)
    CALL("ml_menu_list", "{\"limit\":2}", "");
    expect(strstr(json,"Post Deflicker") && strstr(json,"\"next_cursor\":\"2\""),"page ML settings");
    CALL("ml_menu_list", "{\"cursor\":\"2\",\"limit\":2}", "");
    expect(strstr(json,"Preferred card") && strstr(json,"\"next_cursor\":\"4\""),"resume ML settings");
    CALL("ml_menu_set", "{\"menu\":\"Movie\",\"entry\":\"RAW video\",\"value\":1}", ",\"_mcp\":{\"op_id\":\"rawA\"}");
    CALL("ml_menu_set", "{\"menu\":\"Movie\",\"entry\":\"Two-card RAW\",\"value\":1}", ",\"_mcp\":{\"op_id\":\"rawB\"}");
    expect(strstr(json,"NOT_AVAILABLE_IN_STATE") != NULL,"mutually exclusive RAW recorders");
    CALL("ml_menu_get", "{\"menu\":\"Shoot\",\"entry\":\"Post Deflicker\"}", "");
    expect(strstr(json, "\"text\":\"OFF\"") != NULL, "menu entry is read");
    CALL("ml_menu_get", "{\"menu\":\"Shoot\",\"entry\":\"Nope\"}", "");
    expect(strstr(json, "NOT_FOUND") != NULL, "unknown menu entry is reported");
    CALL("ml_menu_set", "{\"menu\":\"Shoot\",\"entry\":\"Post Deflicker\",\"value\":1}", ",\"_mcp\":{\"op_id\":\"mn1\"}");
    expect(strstr(json, "\"text\":\"ON\"") != NULL, "menu entry is set and read back");
    CALL("ml_menu_set", "{\"menu\":\"MCP\",\"entry\":\"MCP USB writes\",\"value\":4}", ",\"_mcp\":{\"op_id\":\"mn2\"}");
    expect(strstr(json, "UNSUPPORTED") != NULL, "the MCP menu cannot be set");
    CALL("ml_menu_set", "{\"menu\":\"Shoot\",\"entry\":\"Post Deflicker\",\"value\":9}", ",\"_mcp\":{\"op_id\":\"mn3\"}");
    expect(strstr(json, "INVALID_ARGUMENT") != NULL, "a refused menu value is reported");
    CALL("ml_menu_run", "{\"action\":\"creative_make\"}", ",\"_mcp\":{\"op_id\":\"mr1\"}");
    expect(strstr(json, "\"requested\":\"creative_make\"") != NULL, "a listed action runs");
    CALL("ml_menu_run", "{\"action\":\"creative_make\"}", ",\"_mcp\":{\"op_id\":\"mr2\"}");
    expect(strstr(json, "already being made") != NULL, "a second picture is refused");
    CALL("ml_menu_run", "{\"action\":\"precapture_save\"}", ",\"_mcp\":{\"op_id\":\"mr3\"}");
    expect(strstr(json, "not recording") != NULL, "pre-capture needs a recording");
    CALL("ml_menu_run", "{\"action\":\"hdr_merge\"}", ",\"_mcp\":{\"op_id\":\"mr5\"}");
    expect(strstr(json, "\"requested\":\"hdr_merge\"") != NULL, "the merge starts");
    CALL("ml_menu_run", "{\"action\":\"hdr_merge\"}", ",\"_mcp\":{\"op_id\":\"mr6\"}");
    expect(strstr(json, "already running") != NULL, "a second merge is refused");
    CALL("ml_menu_run", "{\"action\":\"hdr_cancel\"}", ",\"_mcp\":{\"op_id\":\"mr7\"}");
    expect(strstr(json, "\"requested\":\"hdr_cancel\"") != NULL, "the merge is cancelled");
    CALL("ml_menu_run", "{\"action\":\"format_card\"}", ",\"_mcp\":{\"op_id\":\"mr4\"}");
    expect(strstr(json, "\"requested\"") == NULL, "an unlisted action is refused");
    CALL("focus_afma_get", "{}", "");
    expect(strstr(json, "\"wide\":3,\"tele\":-4") != NULL, "microadjustment is read");
    CALL("focus_afma_set", args, ",\"_mcp\":{\"op_id\":\"af1\"}");
    expect(strstr(json, "APPROVAL_REQUIRED") != NULL, "microadjustment writes need a grant");
    GRANTED("focus_afma_set", args, "af2");
    expect(strstr(json, "\"wide\":-5,\"tele\":7") != NULL, "microadjustment is written and read back");
    GRANTED("focus_dottune", stop, "af3");
    expect(strstr(json, "no Dot-Tune scan is running") != NULL, "cancel without a scan is refused");
    GRANTED("focus_dottune", go, "af4");
    expect(strstr(json, "\"requested\":\"start\"") != NULL, "scan starts");
    GRANTED("focus_dottune", go, "af5");
    expect(strstr(json, "scan is running") != NULL, "a second scan is refused");
    CALL("focus_halfpress", "{\"hold_ms\":100}", ",\"_mcp\":{\"op_id\":\"hp1\"}");
    expect(strstr(json, "scan is running") != NULL, "half-press is refused during a scan");
    CALL("focus_afma_get", "{}", "");
    expect(strstr(json, "\"scan\":\"running\"") != NULL, "scan state is visible");
    GRANTED("focus_dottune", stop, "af6");
    expect(strstr(json, "\"requested\":\"cancel\"") != NULL, "scan is cancelled");
    CALL("focus_halfpress", "{\"hold_ms\":100}", ",\"_mcp\":{\"op_id\":\"hp2\"}");
    expect(strstr(json, "\"seen\":true") != NULL, "half-press is reported");
}

static void test_batch_rollback(void)
{
    char json[2048];
    int tick;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":430,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"iso\",\"value\":\"160\"},\"_mcp\":{\"op_id\":\"iso160\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"160\"") != NULL, "iso starts at 160");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":431,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"rollback_on_failure\",\"changes\":[{\"key\":\"iso\",\"value\":\"200\"},{\"key\":\"wb_shift_ba\",\"value\":\"12\"},{\"key\":\"aperture\",\"value\":\"300\"}]},\"_mcp\":{\"op_id\":\"batch1\"}}}", json, sizeof(json));
    expect(strstr(json, "PARTIAL") != NULL, "failed batch is partial");
    expect(strstr(json, "\"rolled_back\":true") != NULL, "failed batch rolls back");
    expect(strstr(json, "skipped") != NULL, "later batch changes are not applied after rollback");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":432,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"iso\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"160\"") != NULL, "rollback restores iso");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":433,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"best_effort\",\"changes\":[{\"key\":\"iso\",\"value\":\"180\"},{\"key\":\"wb_shift_ba\",\"value\":\"12\"},{\"key\":\"aperture\",\"value\":\"300\"}]},\"_mcp\":{\"op_id\":\"batch2\"}}}", json, sizeof(json));
    expect(strstr(json, "PARTIAL") != NULL, "best effort reports the failed key");
    expect(strstr(json, "\"rolled_back\":false") != NULL, "best effort does not roll back");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":434,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"iso\",\"aperture\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"180\"") != NULL, "best effort keeps the successful iso change");
    expect(strstr(json, "\"value\":\"300\"") != NULL, "best effort applies the change after a failure");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":435,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"iso\",\"value\":\"999999999999\"},\"_mcp\":{\"op_id\":\"isobig\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL, "an overflowing iso is rejected");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":436,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"iso\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"180\"") != NULL, "an overflowing iso leaves the previous value");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":442,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"iso\",\"value\":\"999999\"},\"_mcp\":{\"op_id\":\"isorange\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL && strstr(json, "not_applied") != NULL, "an out-of-range iso is rejected before it is applied");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":443,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"aperture\",\"value\":\"9999\"},\"_mcp\":{\"op_id\":\"aprange\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL, "an out-of-range aperture is rejected");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":444,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"iso\",\"aperture\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"180\"") != NULL && strstr(json, "\"value\":\"300\"") != NULL, "out-of-range requests leave iso and aperture unchanged");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":437,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"rollback_on_failure\",\"changes\":[{\"key\":\"iso\",\"value\":\"250\"},{\"key\":\"this-key-is-longer-than-the-setting-name-buffer\",\"value\":\"1\"}]},\"_mcp\":{\"op_id\":\"batch3\"}}}", json, sizeof(json));
    expect(strstr(json, "setting key does not fit") != NULL || strstr(json, "string exceeds maxLength") != NULL, "a too-long setting key is rejected");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":438,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"iso\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"180\"") != NULL, "a too-long setting key does not leave the earlier change");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":439,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"this-key-is-longer-than-the-setting-name-buffer\"]}}}", json, sizeof(json));
    expect((strstr(json, "setting key does not fit") != NULL || strstr(json, "string exceeds maxLength") != NULL) && strstr(json, "\"value\"") == NULL, "a too-long get key is not looked up");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":440,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"iso\",\"value\":\"123456789012345678901234567890123456789012345678\"},\"_mcp\":{\"op_id\":\"isolong\"}}}", json, sizeof(json));
    expect(strstr(json, "string field too long") != NULL || strstr(json, "INVALID_ARGUMENT") != NULL, "a truncated setting value is rejected");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":441,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"iso\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"180\"") != NULL, "a too-long setting value leaves the previous iso");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":445,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"best_effort\",\"changes\":[{\"key\":\"iso\",\"value\":\"250\"},{\"key\":\"wb_shift_ba\",\"value\":true}]},\"_mcp\":{\"op_id\":\"batchval\"}}}", json, sizeof(json));
    expect(strstr(json, "batch value must be string or integer") != NULL, "a bad later batch value is rejected");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":446,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"iso\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"180\"") != NULL, "a bad later batch value applies nothing");
}

static void test_observed(void)
{
    char json[4096];
    rpc("{\"jsonrpc\":\"2.0\",\"id\":410,\"method\":\"tools/call\",\"params\":{\"name\":\"video_formats\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "full-hd") != NULL, "current movie mode label");
    expect(strstr(json, "\"fps\":25") != NULL, "current movie mode fps");
    expect(strstr(json, "only the current movie mode") != NULL, "movie catalog is not invented");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":411,\"method\":\"tools/call\",\"params\":{\"name\":\"video_formats\",\"arguments\":{\"backend\":\"ml_raw\"}}}", json, sizeof(json));
    expect(strstr(json,"2232,1261") && strstr(json,"2304,1296") && strstr(json,"4104,2166") &&
           strstr(json,"rawusb") && strstr(json,"observed\":false"),"ML RAW routes and dimensions");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":412,\"method\":\"tools/call\",\"params\":{\"name\":\"power_autosleep_get\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"timeout_s\":30") != NULL, "observed auto power-off");
    expect(strstr(json, "\"enabled\":true") != NULL, "auto power-off enabled when timeout is set");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":413,\"method\":\"tools/call\",\"params\":{\"name\":\"power_status\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"display\":true") != NULL, "observed display");
    expect(strstr(json, "\"autosleep_s\":30") != NULL, "power status includes auto power-off");
    expect(strstr(json, "\"keepawake\":false") != NULL, "keep-awake is off until requested");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":416,\"method\":\"tools/call\",\"params\":{\"name\":\"power_keepawake\",\"arguments\":{\"duration_s\":1},\"_mcp\":{\"op_id\":\"awk1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"effective\":true") != NULL, "keep-awake is accepted");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":417,\"method\":\"tools/call\",\"params\":{\"name\":\"power_status\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"keepawake\":true") != NULL, "power status shows the keep-awake lease");
    {
        int tick;
        for (tick = 0; tick < 2001; tick++) plat_now_ms();
    }
    rpc("{\"jsonrpc\":\"2.0\",\"id\":418,\"method\":\"tools/call\",\"params\":{\"name\":\"power_status\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"keepawake\":false") != NULL, "keep-awake ends when its duration elapses");
    expect(mcp_keepawake_id[0] == 0, "an elapsed keep-awake lease is cleared");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":414,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"aperture\",\"value\":\"280\"},\"_mcp\":{\"op_id\":\"ap280\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"280\"") != NULL, "aperture readback matches the stored value");
    expect(strstr(json, "confirmed") != NULL, "aperture set is confirmed");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":415,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"aperture\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"280\"") != NULL, "aperture get returns the stored value");
}

static void test_journal_boundaries(void)
{
    char json[1024];
    char etag[80];
    char args[320];
    char grant[96];
    char req[640];
    uint8_t gotb[8];
    uint32_t got = 0;
    plat_set_profile(4);
    plat_set_writes_unlocked(1);
    mcp_host_failpoint = 0;
    {
        int tick;
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        nonce_reset();
    }
    plat_fs_write_all("B:/DCIM/REPL.BIN", (const uint8_t *)"ORIGINAL", 8);
    expect(grab_etag("/DCIM/REPL.BIN", etag, sizeof(etag)) == 0, "boundary etag");
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/REPL.BIN\",\"size\":\"3\",\"expected_etag\":\"%s\"}", etag);
    make_grant("jb2", "fs_truncate", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":402,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_truncate\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"jb2\",\"grant\":\"%s\"}}}", args, grant);
    mcp_host_failpoint = 2;
    rpc(req, json, sizeof(json));
    expect(strstr(json, "injected journal boundary") != NULL, "journal boundary before staging does not apply");
    got = 0;
    expect(plat_fs_read("B:/DCIM/REPL.BIN", 0, gotb, 8, &got) == 0 && got == 8 && memcmp(gotb, "ORIGINAL", 8) == 0, "original remains before staging");
    make_grant("jb4", "fs_truncate", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":403,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_truncate\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"jb4\",\"grant\":\"%s\"}}}", args, grant);
    mcp_host_failpoint = 4;
    rpc(req, json, sizeof(json));
    expect(strstr(json, "unknown") != NULL, "boundary after backup is unknown");
    mcp_fs_recover();
    got = 0;
    expect(plat_fs_read("B:/DCIM/REPL.BIN", 0, gotb, 8, &got) == 0 && got == 8 && memcmp(gotb, "ORIGINAL", 8) == 0, "recovery restores the backup");
    expect(grab_etag("/DCIM/REPL.BIN", etag, sizeof(etag)) == 0, "etag after recovery");
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/REPL.BIN\",\"size\":\"3\",\"expected_etag\":\"%s\"}", etag);
    make_grant("jb5", "fs_truncate", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":404,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_truncate\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"jb5\",\"grant\":\"%s\"}}}", args, grant);
    mcp_host_failpoint = 5;
    rpc(req, json, sizeof(json));
    expect(strstr(json, "unknown") != NULL, "boundary after publish is unknown");
    mcp_fs_recover();
    got = 0;
    expect(plat_fs_read("B:/DCIM/REPL.BIN", 0, gotb, 3, &got) == 0 && got == 3 && memcmp(gotb, "ORI", 3) == 0, "published bytes stay after recovery");
}

static void test_delete_space(void)
{
    char json[1024];
    char etag[80];
    char args[320];
    char grant[96];
    char req[640];
    uint64_t before = 0, after = 0;
    int tick;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    plat_set_profile(4);
    plat_set_writes_unlocked(1);
    plat_fs_write_all("B:/DCIM/DEL.BIN", (const uint8_t *)"DEL!", 4);
    expect(grab_etag("/DCIM/DEL.BIN", etag, sizeof(etag)) == 0, "delete etag");
    plat_shooting_free(&before);
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/DEL.BIN\",\"expected_etag\":\"%s\"}", etag);
    make_grant("del1", "fs_delete", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":513,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"del1\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    plat_shooting_free(&after);
    expect(strstr(json, "\"affected\":1") != NULL, "delete reports one affected path");
    expect(strstr(json, "\"bytes\":\"4\"") != NULL, "delete reports the removed size");
    expect(after == before + 4, "delete returns the file bytes to free space");
    expect(!plat_fs_exists("B:/DCIM/DEL.BIN"), "the deleted file is gone");
    plat_fs_write_all("B:/DCIM/TRIM.BIN", (const uint8_t *)"ORIGINAL", 8);
    expect(grab_etag("/DCIM/TRIM.BIN", etag, sizeof(etag)) == 0, "truncate etag");
    plat_shooting_free(&before);
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/TRIM.BIN\",\"size\":\"3\",\"expected_etag\":\"%s\"}", etag);
    make_grant("trim1", "fs_truncate", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":514,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_truncate\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"trim1\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    plat_shooting_free(&after);
    expect(strstr(json, "\"previous_size\":\"8\"") != NULL, "truncate reports the previous size");
    expect(strstr(json, "\"size\":\"3\"") != NULL, "truncate reports the new size");
    expect(after == before + 5, "truncate returns the removed bytes to free space");
    expect(grab_etag("/DCIM/TRIM.BIN", etag, sizeof(etag)) == 0, "grow etag");
    plat_shooting_free(&before);
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/TRIM.BIN\",\"size\":\"6\",\"expected_etag\":\"%s\"}", etag);
    make_grant("grow1", "fs_truncate", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":529,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_truncate\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"grow1\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    plat_shooting_free(&after);
    expect(strstr(json, "\"previous_size\":\"3\"") != NULL, "growing truncate reports the previous size");
    expect(strstr(json, "\"size\":\"6\"") != NULL, "growing truncate reports the extended size");
    expect(before == after + 3, "growing truncate takes the added bytes from free space");
    {
        uint8_t grown[6];
        uint32_t got = 0;
        expect(plat_fs_read("B:/DCIM/TRIM.BIN", 0, grown, 6, &got) == 0 && got == 6, "grown file can be read");
        expect(got == 6 && memcmp(grown, "ORI", 3) == 0 && grown[3] == 0 && grown[4] == 0 && grown[5] == 0, "the extended bytes are zero");
    }
    expect(grab_etag("/DCIM/TRIM.BIN", etag, sizeof(etag)) == 0, "large grow etag");
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/TRIM.BIN\",\"size\":\"20000\",\"expected_etag\":\"%s\"}", etag);
    make_grant("grow2", "fs_truncate", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":530,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_truncate\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"grow2\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"size\":\"20000\"") != NULL, "a truncate larger than one verify chunk succeeds");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    plat_fs_write_all("B:/DCIM/COPYSRC.BIN", (const uint8_t *)"COPY", 4);
    plat_shooting_free(&before);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":519,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_copy\",\"arguments\":{\"src_volume\":\"sd\",\"src_path\":\"/DCIM/COPYSRC.BIN\",\"dst_volume\":\"sd\",\"dst_path\":\"/DCIM/COPYDST.BIN\"},\"_mcp\":{\"op_id\":\"cpy1\"}}}", json, sizeof(json));
    plat_shooting_free(&after);
    expect(strstr(json, "\"bytes\":\"4\"") != NULL, "copy reports the source size");
    expect(after + 4 == before, "copy reduces free space by the source size");
    expect(plat_fs_exists("B:/DCIM/COPYSRC.BIN") && plat_fs_exists("B:/DCIM/COPYDST.BIN"), "copy keeps the source and the destination");
    plat_fs_mkdir("B:/DCIM/COPYDIR");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":518,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_copy\",\"arguments\":{\"src_volume\":\"sd\",\"src_path\":\"/DCIM/COPYDIR\",\"dst_volume\":\"sd\",\"dst_path\":\"/DCIM/COPYDIR2\"},\"_mcp\":{\"op_id\":\"cpydir\"}}}", json, sizeof(json));
    expect(strstr(json, "INVALID_ARGUMENT") != NULL && !plat_fs_exists("B:/DCIM/COPYDIR2"),
           "fs_copy refuses a directory source");
    plat_fs_remove("B:/DCIM/COPYDIR");
    plat_fs_write_all("B:/DCIM/COPYDST.BIN", (const uint8_t *)"OLDDEST!", 8);
    plat_shooting_free(&before);
    snprintf(args, sizeof(args), "{\"src_volume\":\"sd\",\"src_path\":\"/DCIM/COPYSRC.BIN\",\"dst_volume\":\"sd\",\"dst_path\":\"/DCIM/COPYDST.BIN\",\"overwrite\":true}");
    make_grant("cpy2", "fs_copy", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":522,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_copy\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"cpy2\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    plat_shooting_free(&after);
    expect(strstr(json, "\"bytes\":\"4\"") != NULL, "overwrite copy reports the new size");
    expect(strstr(json, "\"replaced_bytes\":\"8\"") != NULL, "overwrite copy reports the replaced size");
    expect(after == before + 4, "replacing 8 bytes with 4 returns the difference");
    plat_fs_write_all("B:/DCIM/MOVSRC.BIN", (const uint8_t *)"MOVE", 4);
    expect(grab_etag("/DCIM/MOVSRC.BIN", etag, sizeof(etag)) == 0, "move etag");
    plat_shooting_free(&before);
    snprintf(args, sizeof(args), "{\"src_volume\":\"sd\",\"src_path\":\"/DCIM/MOVSRC.BIN\",\"dst_volume\":\"sd\",\"dst_path\":\"/DCIM/MOVDST.BIN\",\"expected_etag\":\"%s\"}", etag);
    make_grant("mov1", "fs_move", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":520,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_move\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"mov1\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    plat_shooting_free(&after);
    expect(strstr(json, "\"same_volume\":true") != NULL, "a same-card move is marked same volume");
    expect(after == before, "a same-card move does not change free space");
    expect(!plat_fs_exists("B:/DCIM/MOVSRC.BIN") && plat_fs_exists("B:/DCIM/MOVDST.BIN"), "a move leaves only the destination");
    {
        uint64_t sd_before = 0, sd_after = 0, cf_before = 0, cf_after = 0, total = 0;
        int writable = 0;
        uint32_t gen = 0;
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        plat_fs_write_all("B:/DCIM/XVOL.BIN", (const uint8_t *)"XVOL", 4);
        expect(grab_etag("/DCIM/XVOL.BIN", etag, sizeof(etag)) == 0, "cross-volume etag");
        plat_fs_space("sd", &sd_before, &total, &writable, &gen);
        plat_fs_space("cf", &cf_before, &total, &writable, &gen);
        snprintf(args, sizeof(args), "{\"src_volume\":\"sd\",\"src_path\":\"/DCIM/XVOL.BIN\",\"dst_volume\":\"cf\",\"dst_path\":\"/DCIM/XVOL.BIN\",\"expected_etag\":\"%s\"}", etag);
        make_grant("xvol", "fs_move", args, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":521,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_move\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"xvol\",\"grant\":\"%s\"}}}", args, grant);
        rpc(req, json, sizeof(json));
        plat_fs_space("sd", &sd_after, &total, &writable, &gen);
        plat_fs_space("cf", &cf_after, &total, &writable, &gen);
        expect(strstr(json, "\"same_volume\":false") != NULL, "a card-to-card move is not same volume");
        expect(sd_after == sd_before + 4, "the source card gains the moved bytes");
        expect(cf_after + 4 == cf_before, "the destination card loses the moved bytes");
        expect(!plat_fs_exists("B:/DCIM/XVOL.BIN") && plat_fs_exists("A:/DCIM/XVOL.BIN"), "the file is only on the destination card");
    }
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    plat_fs_write_all("B:/DCIM/OVRSRC.BIN", (const uint8_t *)"OVER", 4);
    plat_fs_write_all("B:/DCIM/MOVDST.BIN", (const uint8_t *)"OLDDEST!", 8);
    expect(grab_etag("/DCIM/OVRSRC.BIN", etag, sizeof(etag)) == 0, "overwrite move etag");
    plat_shooting_free(&before);
    snprintf(args, sizeof(args), "{\"src_volume\":\"sd\",\"src_path\":\"/DCIM/OVRSRC.BIN\",\"dst_volume\":\"sd\",\"dst_path\":\"/DCIM/MOVDST.BIN\",\"overwrite\":true,\"expected_etag\":\"%s\"}", etag);
    make_grant("mov2", "fs_move", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":523,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_move\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"mov2\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    plat_shooting_free(&after);
    expect(strstr(json, "\"replaced_bytes\":\"8\"") != NULL, "overwrite move reports the replaced size");
    expect(after == before + 8, "replacing a larger file returns its bytes");
    expect(!plat_fs_exists("B:/DCIM/OVRSRC.BIN") && plat_fs_exists("B:/DCIM/MOVDST.BIN"), "overwrite move leaves only the destination");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    plat_fs_write_all("B:/DCIM/RENSRC.BIN", (const uint8_t *)"REN!", 4);
    plat_fs_write_all("B:/DCIM/RENDST.BIN", (const uint8_t *)"OLDNAME!", 8);
    expect(grab_etag("/DCIM/RENSRC.BIN", etag, sizeof(etag)) == 0, "rename etag");
    plat_shooting_free(&before);
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/RENSRC.BIN\",\"new_path\":\"/DCIM/RENDST.BIN\",\"overwrite\":true,\"expected_etag\":\"%s\"}", etag);
    make_grant("ren2", "fs_rename", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":528,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_rename\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"ren2\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    plat_shooting_free(&after);
    expect(strstr(json, "\"bytes\":\"4\"") != NULL, "rename reports the source size");
    expect(strstr(json, "\"replaced_bytes\":\"8\"") != NULL, "rename reports the replaced size");
    expect(after == before + 8, "rename returns the replaced file's bytes");
    expect(!plat_fs_exists("B:/DCIM/RENSRC.BIN") && plat_fs_exists("B:/DCIM/RENDST.BIN"), "rename leaves only the new path");
    {
        const char *idp;
        char upid[64];
        mcp_handle *upload;
        int n = 0;
        uint64_t staged = 0, committed = 0;
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        rpc("{\"jsonrpc\":\"2.0\",\"id\":515,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/NEW.BIN\",\"mode\":\"create\",\"size\":\"4\"},\"_mcp\":{\"op_id\":\"upb\"}}}", json, sizeof(json));
        idp = strstr(json, "up-");
        expect(idp != NULL, "upload begin returns an id");
        if (idp) {
            while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(upid)) {
                upid[n] = idp[n];
                n++;
            }
            upid[n] = 0;
            upload = mcp_handle_find_str(upid);
            expect(upload != NULL, "upload handle is open");
            if (upload) {
                plat_fs_write_all(upload->stage_path, (const uint8_t *)"NEW!", 4);
                upload->received = 4;
                plat_shooting_free(&staged);
                snprintf(args, sizeof(args), "{\"upload_id\":\"%s\"}", upid);
                make_grant("upc", "fs_write_commit", args, grant);
                snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":516,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_commit\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"upc\",\"grant\":\"%s\"}}}", args, grant);
                rpc(req, json, sizeof(json));
                plat_shooting_free(&committed);
                expect(strstr(json, "\"previous_size\":\"0\"") != NULL, "a new upload had no previous file");
                expect(strstr(json, "\"size\":\"4\"") != NULL, "the committed upload reports its size");
                expect(committed == staged, "commit keeps the bytes already stored in staging");
                expect(plat_fs_exists("B:/DCIM/NEW.BIN"), "the committed file is on the card");
            }
        }
        {
            const char *idp;
            char upid[64];
            mcp_handle *upload;
            int n = 0;
            for (tick = 0; tick < 1001; tick++) plat_now_ms();
            rpc("{\"jsonrpc\":\"2.0\",\"id\":517,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/CORR.BIN\",\"mode\":\"create\",\"size\":\"4\"},\"_mcp\":{\"op_id\":\"upx\"}}}", json, sizeof(json));
            idp = strstr(json, "up-");
            expect(idp != NULL, "corrupt-publish upload begins");
            if (idp) {
                while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(upid)) {
                    upid[n] = idp[n];
                    n++;
                }
                upid[n] = 0;
                upload = mcp_handle_find_str(upid);
                expect(upload != NULL, "corrupt-publish upload handle is open");
                if (upload) {
                    plat_fs_write_all(upload->stage_path, (const uint8_t *)"GOOD", 4);
                    upload->received = 4;
                    mcp_host_corrupt_publish = 1;
                    snprintf(args, sizeof(args), "{\"upload_id\":\"%s\"}", upid);
                    make_grant("upz", "fs_write_commit", args, grant);
                    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":518,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_commit\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"upz\",\"grant\":\"%s\"}}}", args, grant);
                    rpc(req, json, sizeof(json));
                    expect(strstr(json, "CHECKSUM_MISMATCH") != NULL, "a published file that does not match the staged digest is rejected");
                }
            }
            plat_fs_remove("B:/DCIM/CORR.BIN");
        }
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        expect(grab_etag("/DCIM/NEW.BIN", etag, sizeof(etag)) == 0, "append etag");
        snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/NEW.BIN\",\"mode\":\"append\",\"size\":\"3\",\"expected_etag\":\"%s\"}", etag);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":524,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"apa\"}}}", args);
        rpc(req, json, sizeof(json));
        idp = strstr(json, "up-");
        expect(idp != NULL, "append begin returns an id");
        if (idp) {
            n = 0;
            while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(upid)) {
                upid[n] = idp[n];
                n++;
            }
            upid[n] = 0;
            upload = mcp_handle_find_str(upid);
            expect(upload != NULL, "append upload handle is open");
            if (upload) {
                uint8_t body[8];
                uint32_t got = 0;
                plat_fs_write_all(upload->stage_path, (const uint8_t *)"END", 3);
                upload->received = 3;
                plat_shooting_free(&staged);
                snprintf(args, sizeof(args), "{\"upload_id\":\"%s\"}", upid);
                make_grant("apc", "fs_write_commit", args, grant);
                snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":525,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_commit\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"apc\",\"grant\":\"%s\"}}}", args, grant);
                rpc(req, json, sizeof(json));
                plat_shooting_free(&committed);
                expect(strstr(json, "\"previous_size\":\"4\"") != NULL, "append reports the previous size");
                expect(strstr(json, "\"size\":\"7\"") != NULL, "append reports the combined size");
                expect(committed == staged, "append commit keeps free space because the new bytes were already staged");
                expect(plat_fs_read("B:/DCIM/NEW.BIN", 0, body, 7, &got) == 0 && got == 7 && memcmp(body, "NEW!END", 7) == 0, "append writes the new bytes after the old ones");
                {
                    char payload[80], finalhex[80];
                    const char *sp = strstr(json, "\"sha256\":\"");
                    const char *fp = strstr(json, "\"file_sha256\":\"");
                    expect(sp != NULL && fp != NULL, "append commit returns payload and file digests");
                    if (sp && fp) {
                        sp += 10;
                        fp += 15;
                        memcpy(payload, sp, 64);
                        payload[64] = 0;
                        memcpy(finalhex, fp, 64);
                        finalhex[64] = 0;
                        expect(strcmp(payload, finalhex) != 0, "an append payload digest differs from the published file");
                        rpc("{\"jsonrpc\":\"2.0\",\"id\":532,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_hash\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/NEW.BIN\",\"algorithm\":\"sha256\"}}}", json, sizeof(json));
                        expect(strstr(json, finalhex) != NULL, "file digest matches a later hash of the published file");
                        plat_fs_write_all("B:/DCIM/PAY.BIN", (const uint8_t *)"END", 3);
                        rpc("{\"jsonrpc\":\"2.0\",\"id\":533,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_hash\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/PAY.BIN\",\"algorithm\":\"sha256\"}}}", json, sizeof(json));
                        expect(strstr(json, payload) != NULL, "payload digest matches a hash of the uploaded bytes");
                    }
                }
            }
        }
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        expect(grab_etag("/DCIM/NEW.BIN", etag, sizeof(etag)) == 0, "patch etag");
        snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/NEW.BIN\",\"mode\":\"patch\",\"size\":\"3\",\"expected_etag\":\"%s\",\"ranges\":[{\"offset\":\"4\",\"length\":\"3\"}]}", etag);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":526,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"pta\"}}}", args);
        rpc(req, json, sizeof(json));
        idp = strstr(json, "up-");
        expect(idp != NULL, "patch begin returns an id");
        if (idp) {
            n = 0;
            while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(upid)) {
                upid[n] = idp[n];
                n++;
            }
            upid[n] = 0;
            upload = mcp_handle_find_str(upid);
            expect(upload != NULL, "patch upload handle is open");
            if (upload) {
                uint8_t body[8];
                uint32_t got = 0;
                plat_fs_write_all(upload->stage_path, (const uint8_t *)"XXX", 3);
                upload->received = 3;
                plat_shooting_free(&staged);
                snprintf(args, sizeof(args), "{\"upload_id\":\"%s\"}", upid);
                make_grant("ptc", "fs_write_commit", args, grant);
                snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":527,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_commit\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"ptc\",\"grant\":\"%s\"}}}", args, grant);
                rpc(req, json, sizeof(json));
                plat_shooting_free(&committed);
                expect(strstr(json, "\"previous_size\":\"7\"") != NULL, "patch reports the previous size");
                expect(strstr(json, "\"size\":\"7\"") != NULL, "an in-place patch keeps the file size");
                expect(committed == staged + 3, "patch commit returns the staging bytes when the file size stays the same");
                expect(plat_fs_read("B:/DCIM/NEW.BIN", 0, body, 7, &got) == 0 && got == 7 && memcmp(body, "NEW!XXX", 7) == 0, "patch replaces the selected bytes");
            }
        }
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        nonce_reset();
        expect(grab_etag("/DCIM/NEW.BIN", etag, sizeof(etag)) == 0, "patch missing-length etag");
        snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/NEW.BIN\",\"mode\":\"patch\",\"size\":\"4\",\"expected_etag\":\"%s\",\"ranges\":[{\"offset\":\"0\"},{\"offset\":\"50\",\"length\":\"2\"}]}", etag);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":529,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"ptbad\"}}}", args);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "patch range requires offset and length") != NULL || strstr(json, "INVALID_ARGUMENT") != NULL, "a patch range cannot borrow the next length");
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        nonce_reset();
        expect(grab_etag("/DCIM/NEW.BIN", etag, sizeof(etag)) == 0, "patch junk-length etag");
        snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/NEW.BIN\",\"mode\":\"patch\",\"size\":\"3\",\"expected_etag\":\"%s\",\"ranges\":[{\"offset\":\"0\",\"length\":\"3abc\"}]}", etag);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":528,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"ptjunk\"}}}", args);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "all digits") != NULL || strstr(json, "INVALID_ARGUMENT") != NULL, "patch length rejects a digit prefix");
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        nonce_reset();
        expect(grab_etag("/DCIM/NEW.BIN", etag, sizeof(etag)) == 0, "patch decoy-field etag");
        snprintf(args, sizeof(args),
                 "{\"volume\":\"sd\",\"path\":\"/DCIM/NEW.BIN\",\"mode\":\"patch\",\"size\":\"1\",\"expected_etag\":\"%s\","
                 "\"ranges\":[{\"note\":\"\\\"offset\\\":\\\"99\\\"\",\"offset\":\"0\",\"length\":\"1\"}]}",
                 etag);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":531,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"ptspoof\"}}}", args);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "unknown input field") != NULL,
               "patch ranges reject decoy fields and ignore offset text inside strings");
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        nonce_reset();
        expect(grab_etag("/DCIM/NEW.BIN", etag, sizeof(etag)) == 0, "replace etag");
        snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/NEW.BIN\",\"mode\":\"replace\",\"size\":\"2\",\"expected_etag\":\"%s\"}", etag);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":530,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rpa\"}}}", args);
        rpc(req, json, sizeof(json));
        idp = strstr(json, "up-");
        expect(idp != NULL, "replace begin returns an id");
        if (idp) {
            n = 0;
            while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(upid)) {
                upid[n] = idp[n];
                n++;
            }
            upid[n] = 0;
            upload = mcp_handle_find_str(upid);
            expect(upload != NULL, "replace upload handle is open");
            if (upload) {
                uint8_t body[8];
                uint32_t got = 0;
                plat_fs_write_all(upload->stage_path, (const uint8_t *)"AB", 2);
                upload->received = 2;
                plat_shooting_free(&staged);
                snprintf(args, sizeof(args), "{\"upload_id\":\"%s\"}", upid);
                make_grant("rpcmt", "fs_write_commit", args, grant);
                snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":531,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_commit\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rpcmt\",\"grant\":\"%s\"}}}", args, grant);
                rpc(req, json, sizeof(json));
                plat_shooting_free(&committed);
                expect(strstr(json, "\"previous_size\":\"7\"") != NULL, "replace reports the previous size");
                expect(strstr(json, "\"size\":\"2\"") != NULL, "replace reports the new size");
                expect(committed == staged + 7, "replace returns the old file once the staged bytes take its place");
                expect(plat_fs_read("B:/DCIM/NEW.BIN", 0, body, 2, &got) == 0 && got == 2 && memcmp(body, "AB", 2) == 0, "replace writes only the new bytes");
            }
        }
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        plat_fs_write_all("B:/DCIM/STALE.BIN", (const uint8_t *)"AAAA", 4);
        expect(grab_etag("/DCIM/STALE.BIN", etag, sizeof(etag)) == 0, "stale etag");
        snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/STALE.BIN\",\"mode\":\"append\",\"size\":\"1\",\"expected_etag\":\"%s\"}", etag);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":534,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"sta\"}}}", args);
        rpc(req, json, sizeof(json));
        idp = strstr(json, "up-");
        expect(idp != NULL, "stale append begin returns an id");
        if (idp) {
            n = 0;
            while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(upid)) {
                upid[n] = idp[n];
                n++;
            }
            upid[n] = 0;
            upload = mcp_handle_find_str(upid);
            expect(upload != NULL, "stale append handle is open");
            if (upload) {
                uint8_t body[8];
                uint32_t got = 0;
                plat_fs_write_all("B:/DCIM/STALE.BIN", (const uint8_t *)"BBBB", 4);
                plat_fs_write_all(upload->stage_path, (const uint8_t *)"Z", 1);
                upload->received = 1;
                snprintf(args, sizeof(args), "{\"upload_id\":\"%s\"}", upid);
                make_grant("stc", "fs_write_commit", args, grant);
                snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":535,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_commit\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"stc\",\"grant\":\"%s\"}}}", args, grant);
                rpc(req, json, sizeof(json));
                expect(strstr(json, "CONFLICT") != NULL, "commit rejects a file that changed after begin");
                expect(plat_fs_read("B:/DCIM/STALE.BIN", 0, body, 4, &got) == 0 && got == 4 && memcmp(body, "BBBB", 4) == 0, "the changed file is left untouched");
                snprintf(args, sizeof(args), "{\"upload_id\":\"%s\"}", upid);
                snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":536,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_abort\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"stb\"}}}", args);
                rpc(req, json, sizeof(json));
                expect(strstr(json, "\"aborted\":true") != NULL, "the rejected upload can still be aborted");
            }
        }
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        rpc("{\"jsonrpc\":\"2.0\",\"id\":517,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/ABORT.BIN\",\"mode\":\"create\",\"size\":\"4\"},\"_mcp\":{\"op_id\":\"aba\"}}}", json, sizeof(json));
        idp = strstr(json, "up-");
        expect(idp != NULL, "abort upload begin returns an id");
        if (idp) {
            n = 0;
            while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(upid)) {
                upid[n] = idp[n];
                n++;
            }
            upid[n] = 0;
            upload = mcp_handle_find_str(upid);
            expect(upload != NULL, "abort upload handle is open");
            if (upload) {
                uint64_t held = 0, returned = 0;
                snprintf(args, sizeof(args), "{\"upload_id\":\"%s\"}", upid);
                snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":541,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_status\",\"arguments\":%s}}", args);
                rpc(req, json, sizeof(json));
                expect(strstr(json, "\"state\":\"staging\"") != NULL && strstr(json, "\"received\":0") != NULL, "an empty upload is still staging");
                plat_fs_write_all(upload->stage_path, (const uint8_t *)"STOP", 4);
                upload->received = 4;
                snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":542,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_status\",\"arguments\":%s}}", args);
                rpc(req, json, sizeof(json));
                expect(strstr(json, "\"state\":\"complete\"") != NULL && strstr(json, "\"received\":4") != NULL && strstr(json, "\"size\":4") != NULL, "a full upload is complete");
                plat_shooting_free(&held);
                snprintf(args, sizeof(args), "{\"upload_id\":\"%s\"}", upid);
                snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":518,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_abort\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"abb\"}}}", args);
                rpc(req, json, sizeof(json));
                plat_shooting_free(&returned);
                expect(strstr(json, "\"aborted\":true") != NULL, "abort reports the upload closed");
                expect(strstr(json, "\"bytes_released\":\"4\"") != NULL, "abort reports the discarded staging size");
                expect(returned == held + 4, "abort returns the staging bytes to free space");
                expect(!plat_fs_exists("B:/DCIM/ABORT.BIN"), "an aborted upload does not create the file");
            }
        }
    }
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":537,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/NEST/CHILD\",\"parents\":true},\"_mcp\":{\"op_id\":\"mkp\"}}}", json, sizeof(json));
    expect(strstr(json, "\"created\":[\"/DCIM/NEST\",\"/DCIM/NEST/CHILD\"]") != NULL, "mkdir reports each directory it created");
    expect(plat_fs_exists("B:/DCIM/NEST") && plat_fs_exists("B:/DCIM/NEST/CHILD"), "the parent and the child directories exist");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    expect(grab_etag("/DCIM/NEST/CHILD", etag, sizeof(etag)) == 0, "empty directory etag");
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/NEST/CHILD\",\"expected_etag\":\"%s\"}", etag);
    make_grant("rmd", "fs_delete", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":545,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rmd\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"bytes\":null") != NULL, "an empty directory delete does not invent a byte count");
    expect(!plat_fs_exists("B:/DCIM/NEST/CHILD") && plat_fs_exists("B:/DCIM/NEST"), "only the empty directory is removed");
    plat_fs_write_all("B:/DCIM/NEST/KEEP.BIN", (const uint8_t *)"X", 1);
    expect(grab_etag("/DCIM/NEST", etag, sizeof(etag)) == 0, "parent directory etag");
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/NEST\",\"expected_etag\":\"%s\"}", etag);
    make_grant("rmp", "fs_delete", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":546,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rmp\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "CONFLICT") != NULL, "a directory with a file is not deleted");
    expect(plat_fs_exists("B:/DCIM/NEST/KEEP.BIN"), "the file inside the directory remains");
    plat_fs_mkdir("B:/MCPSTG");
    plat_fs_write_all("B:/MCPSTG/U99", (const uint8_t *)"X", 1);
    plat_fs_write_all("B:/MCPSTG/T5", (const uint8_t *)"X", 1);
    plat_fs_write_all("B:/MCPSTG/B7", (const uint8_t *)"X", 1);
    mcp_fs_sweep_staging();
    expect(!plat_fs_exists("B:/MCPSTG/U99") && !plat_fs_exists("B:/MCPSTG/T5"), "load sweep removes orphaned uploads and temporaries");
    expect(plat_fs_exists("B:/MCPSTG/B7"), "load sweep keeps replace backups");
    plat_fs_remove("B:/MCPSTG/B7");
    {
        char jid[MCP_ID_MAX], first[MCP_ID_MAX], longres[400];
        int k;
        memset(mcp_jobs, 0, sizeof(mcp_jobs));
        for (k = 0; k < MCP_JOBS; k++) {
            jid[0] = 0;
            expect(mcp_job_create(k & 1 ? "partial" : "unconfirmed", "[]", jid) >= 0, "finished capture jobs fill the table");
            if (!k) strcpy(first, jid);
            plat_now_ms();
        }
        memset(longres, 'a', sizeof(longres) - 1);
        longres[sizeof(longres) - 1] = 0;
        expect(mcp_job_create("succeeded", longres, jid) >= 0, "a full table of unconfirmed and partial jobs is reclaimed");
        expect(mcp_job_find(first) == NULL, "the oldest finished job is the one reclaimed");
        expect(mcp_job_find(jid) && mcp_job_find(jid)->result_truncated, "an oversized job result is flagged, not cut");
        memset(mcp_jobs, 0, sizeof(mcp_jobs));
    }
    {
        char path[176], petag[48];
        static char big[MCP_JSON_MAX + 1];
        int k;
        plat_fs_mkdir("B:/DCIM/LONGPLAN");
        for (k = 0; k < 14; k++) {
            snprintf(path, sizeof(path), "B:/DCIM/LONGPLAN/A_LONG_FILE_NAME_FOR_THE_DELETE_PLAN_DETAILS_%02d.BIN", k);
            plat_fs_write_all(path, (const uint8_t *)"X", 1);
        }
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        expect(grab_etag("/DCIM/LONGPLAN", petag, sizeof(petag)) == 0, "long plan directory etag");
        snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/LONGPLAN\",\"recursive\":true,\"expected_etag\":\"%s\"}", petag);
        make_grant("rml", "fs_delete", args, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":549,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rml\",\"grant\":\"%s\"}}}", args, grant);
        rpc(req, big, sizeof(big));
        expect(strstr(big, "\"step_count\":15") != NULL, "a long delete plan reports every step in the count");
        expect(strstr(big, "\"steps_truncated\":true}") != NULL, "a long delete plan marks the step list truncated");
        expect(strstr(big, "\"steps_truncated\":true}}") != NULL, "the truncated plan still closes the error object");
        for (k = 0; k < 14; k++) {
            snprintf(path, sizeof(path), "B:/DCIM/LONGPLAN/A_LONG_FILE_NAME_FOR_THE_DELETE_PLAN_DETAILS_%02d.BIN", k);
            plat_fs_remove(path);
        }
        plat_fs_remove("B:/DCIM/LONGPLAN");
    }
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/NEST\",\"recursive\":true,\"expected_etag\":\"%s\"}", etag);
    make_grant("rmr", "fs_delete", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":547,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rmr\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "APPROVAL_REQUIRED") != NULL, "recursive delete without confirmation returns the plan");
    expect(plat_fs_exists("B:/DCIM/NEST/KEEP.BIN"), "the plan alone does not delete the file");
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/NEST\",\"recursive\":true,\"confirm_plan\":true,\"expected_etag\":\"%s\"}", etag);
    make_grant("rmc", "fs_delete", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":548,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rmc\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"directory_removed\":true") != NULL, "a confirmed plan removes the directory");
    expect(strstr(json, "\"bytes\":\"1\"") != NULL, "the confirmed plan reports the file bytes");
    expect(!plat_fs_exists("B:/DCIM/NEST") && !plat_fs_exists("B:/DCIM/NEST/KEEP.BIN"), "the directory and its file are gone");
    plat_fs_mkdir("B:/DCIM/OUTER");
    plat_fs_mkdir("B:/DCIM/OUTER/INNER");
    plat_fs_write_all("B:/DCIM/OUTER/A.BIN", (const uint8_t *)"A", 1);
    expect(grab_etag("/DCIM/OUTER", etag, sizeof(etag)) == 0, "nested directory etag");
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/OUTER\",\"recursive\":true,\"confirm_plan\":true,\"expected_etag\":\"%s\"}", etag);
    make_grant("rmn", "fs_delete", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":549,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rmn\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"directory_removed\":true") != NULL, "a nested directory plan removes the tree");
    expect(strstr(json, "\"files\":1") != NULL, "the nested plan counts one file");
    expect(!plat_fs_exists("B:/DCIM/OUTER") && !plat_fs_exists("B:/DCIM/OUTER/INNER") && !plat_fs_exists("B:/DCIM/OUTER/A.BIN"), "the nested tree is gone");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    plat_fs_mkdir("B:/DCIM/DIR2");
    plat_fs_write_all("B:/DCIM/DIR2/ONE.BIN", (const uint8_t *)"1", 1);
    expect(grab_etag("/DCIM/DIR2", etag, sizeof(etag)) == 0, "directory etag before a new file");
    plat_fs_write_all("B:/DCIM/DIR2/TWO.BIN", (const uint8_t *)"2", 1);
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/DIR2\",\"recursive\":true,\"confirm_plan\":true,\"expected_etag\":\"%s\"}", etag);
    make_grant("rms", "fs_delete", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":550,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rms\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "CONFLICT") != NULL, "a directory etag changes when a file is added");
    expect(plat_fs_exists("B:/DCIM/DIR2/ONE.BIN") && plat_fs_exists("B:/DCIM/DIR2/TWO.BIN"), "a stale plan deletes nothing");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":551,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM\",\"limit\":1}}}", json, sizeof(json));
    {
        const char *cp = strstr(json, "\"next_cursor\":\"");
        char cur[40];
        int n = 0;
        expect(cp != NULL, "a partial directory list returns a cursor");
        if (cp) {
            cp += 15;
            while (cp[n] && cp[n] != '"' && n + 1 < (int)sizeof(cur)) {
                cur[n] = cp[n];
                n++;
            }
            cur[n] = 0;
            expect(strchr(cur, ':') != NULL && strrchr(cur, ':') != strchr(cur, ':'), "the directory cursor includes generation and path tag");
            plat_fs_write_all("B:/DCIM/GEN.BIN", (const uint8_t *)"G", 1);
            snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM\",\"cursor\":\"%s\"}", cur);
            snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":552,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":%s}}", args);
            rpc(req, json, sizeof(json));
            expect(strstr(json, "CONFLICT") != NULL, "a write invalidates a directory cursor");
        }
    }
    rpc("{\"jsonrpc\":\"2.0\",\"id\":556,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM\",\"cursor\":\"999999999999:1\"}}}", json, sizeof(json));
    expect(strstr(json, "OUT_OF_RANGE") != NULL, "a huge directory cursor is rejected");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":557,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM\",\"cursor\":\"-1:1\"}}}", json, sizeof(json));
    expect(strstr(json, "INVALID_ARGUMENT") != NULL, "a negative directory cursor is rejected");
    /* New files may be 64 MiB. Replace, append and patch combine or park files and stay at 1 MiB. */
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":558,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/BIG.CR2\",\"mode\":\"create\",\"size\":\"67108865\"},\"_mcp\":{\"op_id\":\"big1\"}}}", json, sizeof(json));
    expect(strstr(json, "QUOTA_EXCEEDED") != NULL, "a new file above 64 MiB is refused");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":559,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/BIG.CR2\",\"mode\":\"replace\",\"size\":\"1048577\",\"expected_etag\":\"e1-1-1\"},\"_mcp\":{\"op_id\":\"big2\"}}}", json, sizeof(json));
    expect(strstr(json, "QUOTA_EXCEEDED") != NULL, "replacing above 1 MiB is still refused");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":560,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/BIG.CR2\",\"mode\":\"create\",\"size\":\"37328557\"},\"_mcp\":{\"op_id\":\"big3\"}}}", json, sizeof(json));
    expect(strstr(json, "up-") != NULL || strstr(json, "NO_SPACE") != NULL, "a 37 MB new file passes the size limit");
    {
        const char *idp = strstr(json, "up-");
        char upid[64]; int n = 0; mcp_handle *upload;
        while (idp && idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(upid)) { upid[n] = idp[n]; n++; }
        upid[n] = 0;
        upload = n ? mcp_handle_find_str(upid) : NULL;
        if (upload) { plat_fs_remove(upload->stage_path); mcp_handle_release(upload); }
    }
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":553,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/BADSHA.BIN\",\"mode\":\"create\",\"size\":\"2\"},\"_mcp\":{\"op_id\":\"bsh\"}}}", json, sizeof(json));
    {
        const char *idp = strstr(json, "up-");
        char upid[64];
        int n = 0;
        mcp_handle *upload;
        expect(idp != NULL, "digest check begin returns an id");
        if (idp) {
            while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(upid)) {
                upid[n] = idp[n];
                n++;
            }
            upid[n] = 0;
            upload = mcp_handle_find_str(upid);
            expect(upload != NULL, "digest check upload is open");
            if (upload) {
                plat_fs_write_all(upload->stage_path, (const uint8_t *)"NO", 2);
                upload->received = 2;
                snprintf(args, sizeof(args), "{\"upload_id\":\"%s\",\"sha256\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}", upid);
                make_grant("bsc", "fs_write_commit", args, grant);
                snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":554,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_commit\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"bsc\",\"grant\":\"%s\"}}}", args, grant);
                rpc(req, json, sizeof(json));
                expect(strstr(json, "CHECKSUM_MISMATCH") != NULL, "a wrong payload digest is rejected");
                expect(!plat_fs_exists("B:/DCIM/BADSHA.BIN"), "a rejected digest does not create the file");
                snprintf(args, sizeof(args), "{\"upload_id\":\"%s\"}", upid);
                snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":555,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_abort\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"bsa\"}}}", args);
                rpc(req, json, sizeof(json));
            }
        }
    }
    plat_fs_write_all("B:/DCIM/KEEP.BIN", (const uint8_t *)"KEEP", 4);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":538,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_create\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/KEEP.BIN\",\"exclusive\":false},\"_mcp\":{\"op_id\":\"cr1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"created\":false") != NULL && strstr(json, "\"size\":\"4\"") != NULL, "a non-exclusive create reports the existing size");
    {
        uint8_t body[4];
        uint32_t got = 0;
        expect(plat_fs_read("B:/DCIM/KEEP.BIN", 0, body, 4, &got) == 0 && got == 4 && memcmp(body, "KEEP", 4) == 0, "a non-exclusive create does not clear the file");
    }
    rpc("{\"jsonrpc\":\"2.0\",\"id\":539,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_create\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/KEEP.BIN\"},\"_mcp\":{\"op_id\":\"cr2\"}}}", json, sizeof(json));
    expect(strstr(json, "CONFLICT") != NULL, "an exclusive create rejects an existing file");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":540,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_create\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/FRESH.BIN\"},\"_mcp\":{\"op_id\":\"cr3\"}}}", json, sizeof(json));
    expect(strstr(json, "\"created\":true") != NULL && strstr(json, "\"size\":\"0\"") != NULL, "a new file is created empty");
    expect(plat_fs_exists("B:/DCIM/FRESH.BIN"), "the new empty file is on the card");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    {
        int isd = 0;
        uint32_t sz = 0, mt = 0, at = 0;
        uint64_t before_read = 0, during = 0, after_close = 0;
        const char *idp;
        char oid[64];
        int n = 0;
        expect(plat_fs_stat("B:/DCIM/README.TXT", &isd, &sz, &mt, &at) == 0 && sz > 0, "readme has bytes to read");
        plat_shooting_free(&before_read);
        rpc("{\"jsonrpc\":\"2.0\",\"id\":543,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/README.TXT\",\"length\":32}}}", json, sizeof(json));
        plat_shooting_free(&during);
        expect(during == before_read, "fs_read must not copy onto the card");
        idp = strstr(json, "obj-");
        expect(idp != NULL, "read returns an object id");
        if (idp) {
            while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(oid)) {
                oid[n] = idp[n];
                n++;
            }
            oid[n] = 0;
            snprintf(args, sizeof(args), "{\"object_id\":\"%s\"}", oid);
            snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":544,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_transfer_close\",\"arguments\":%s}}", args);
            rpc(req, json, sizeof(json));
            plat_shooting_free(&after_close);
            expect(strstr(json, "\"closed\":true") != NULL, "close reports the handle released");
            expect(after_close == before_read, "close leaves free space unchanged");
        }
    }
}

static void test_short_and_alloc(void)
{
    char json[1024];
    char etag[80];
    char args[320];
    char grant[96];
    char req[640];
    uint8_t gotb[8];
    uint32_t got = 0;
    int i;
    for (i = 0; i < 1001; i++) plat_now_ms();
    nonce_reset();
    mcp_host_failpoint = 0;
    mcp_host_fail_skip = 0;
    plat_fs_write_all("B:/DCIM/SHORT.BIN", (const uint8_t *)"ORIGINAL", 8);
    expect(grab_etag("/DCIM/SHORT.BIN", etag, sizeof(etag)) == 0, "short-write etag");
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/SHORT.BIN\",\"size\":\"3\",\"expected_etag\":\"%s\"}", etag);
    make_grant("sh6", "fs_truncate", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":460,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_truncate\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"sh6\",\"grant\":\"%s\"}}}", args, grant);
    mcp_host_failpoint = 6;
    rpc(req, json, sizeof(json));
    expect(strstr(json, "staging write failed") != NULL, "short staging write is an error");
    expect(strstr(json, "not_applied") != NULL, "short staging write does not apply");
    got = 0;
    expect(plat_fs_read("B:/DCIM/SHORT.BIN", 0, gotb, 8, &got) == 0 && got == 8 && memcmp(gotb, "ORIGINAL", 8) == 0, "original remains after a short staging write");
    make_grant("sh7", "fs_truncate", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":461,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_truncate\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"sh7\",\"grant\":\"%s\"}}}", args, grant);
    mcp_host_failpoint = 7;
    /* Skip the truncate buffer to fail verification. */
    mcp_host_fail_skip = 1;
    rpc(req, json, sizeof(json));
    expect(strstr(json, "QUOTA_EXCEEDED") != NULL, "allocation failure is reported");
    expect(strstr(json, "verify buffer failed") != NULL, "the staged-replace verify buffer failed");
    expect(strstr(json, "not_applied") != NULL, "allocation failure does not apply");
    got = 0;
    expect(plat_fs_read("B:/DCIM/SHORT.BIN", 0, gotb, 8, &got) == 0 && got == 8 && memcmp(gotb, "ORIGINAL", 8) == 0, "original remains after an allocation failure");
    mcp_host_failpoint = 0;
    mcp_host_fail_skip = 0;
    {
        /* Large I/O buffer unavailable: the etag falls back to 256-byte reads
         * and must come out the same. */
        static uint8_t big[40000];
        char e1[64], e2[64];
        for (i = 0; i < (int)sizeof(big); i++) big[i] = (uint8_t)(i * 31 + 3);
        plat_fs_write_all("B:/DCIM/BIG.BIN", big, sizeof(big));
        expect(grab_etag("/DCIM/BIG.BIN", e1, sizeof(e1)) == 0, "big etag");
        mcp_host_failpoint = 7;
        mcp_host_fail_skip = 0;
        expect(grab_etag("/DCIM/BIG.BIN", e2, sizeof(e2)) == 0, "big etag without heap buffer");
        mcp_host_failpoint = 0;
        expect(strcmp(e1, e2) == 0, "etag does not depend on the I/O buffer size");
        plat_fs_remove("B:/DCIM/BIG.BIN");
    }
}

static void test_tasks(void)
{
    char json[2048];
    plat_set_profile(4);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":480,\"method\":\"tools/call\",\"params\":{\"name\":\"diag_tasks\",\"arguments\":{\"limit\":1}}}", json, sizeof(json));
    expect(strstr(json, "\"name\":\"idle\"") != NULL, "first task name is idle");
    expect(strstr(json, "\"next_cursor\":\"2\"") != NULL, "task list pages by id");
    expect(strstr(json, "tasks are not changed") != NULL, "task list does not claim control");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":481,\"method\":\"tools/call\",\"params\":{\"name\":\"diag_tasks\",\"arguments\":{\"cursor\":\"2\",\"limit\":8}}}", json, sizeof(json));
    expect(strstr(json, "\"name\":\"mcpusb\"") != NULL, "second task name is the module");
    expect(strstr(json, "\"next_cursor\":null") != NULL, "task list ends after the last id");
}

static void test_focus_queue(void)
{
    char json[1024];
    plat_set_profile(4);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":502,\"method\":\"tools/call\",\"params\":{\"name\":\"focus_drive\",\"arguments\":{\"direction\":\"near\",\"steps\":3},\"_mcp\":{\"op_id\":\"foc1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"requested\":3") != NULL, "focus drive reports the requested steps");
    expect(strstr(json, "\"completed\":3") != NULL, "focus drive reports the finished steps");
    expect(strstr(json, "\"confirmed\":3") != NULL, "focus drive reports the steps the camera confirmed");
    expect(strstr(json, "\"distance_before_cm\":150") != NULL, "focus drive reports the distance before the queue");
    expect(strstr(json, "\"distance_after_cm\":150") != NULL, "focus drive reports the distance after the queue");
    expect(strstr(json, "\"moved\":false") != NULL, "an unchanged focus distance is not movement");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":503,\"method\":\"tools/call\",\"params\":{\"name\":\"focus_drive\",\"arguments\":{\"direction\":\"far\",\"steps\":1,\"step_size\":4},\"_mcp\":{\"op_id\":\"foc2\"}}}", json, sizeof(json));
    expect(strstr(json, "step_size\":4") == NULL && strstr(json, "\"error\"") != NULL, "a focus step size above 3 is rejected");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":504,\"method\":\"tools/call\",\"params\":{\"name\":\"focus_autofocus\",\"arguments\":{\"region\":{\"x\":1,\"y\":1,\"w\":1,\"h\":1}},\"_mcp\":{\"op_id\":\"foc3\"}}}", json, sizeof(json));
    expect(strstr(json, "focus region is not applied") != NULL, "a focus region is not silently ignored");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":505,\"method\":\"tools/call\",\"params\":{\"name\":\"focus_autofocus\",\"arguments\":{},\"_mcp\":{\"op_id\":\"foc4\"}}}", json, sizeof(json));
    expect(strstr(json, "\"confirmed\":false") != NULL, "fake autofocus does not invent a lock");
    expect(strstr(json, "\"unknown\":true") != NULL, "unconfirmed autofocus stays unknown");
    expect(strstr(json, "\"waited_ms\":0") != NULL, "fake autofocus does not claim a wait");
    expect(strstr(json, "\"applied_timeout_ms\":0") != NULL, "fake autofocus does not apply a timeout");
    expect(strstr(json, "\"distance_cm\":150") != NULL, "autofocus reports the observed focus distance");
}

static void test_bracket_partial(void)
{
    char json[2048];
    char now[16];
    plat_set_profile(4);
    plat_setting_set("exposure_compensation", "4");
    mcp_host_failpoint = 8;
    mcp_host_fail_skip = 1;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":501,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_bracket\",\"arguments\":{\"ev_offsets\":[-4,4],\"restore\":true},\"_mcp\":{\"op_id\":\"brkp\"}}}", json, sizeof(json));
    expect(strstr(json, "PARTIAL") != NULL, "a bracket that loses a later file is partial");
    expect(strstr(json, "\"completed\":1") != NULL, "the earlier bracket file is kept");
    expect(strstr(json, "\"restored\":true") != NULL, "bracket exposure is restored after a later failure");
    now[0] = 0;
    plat_setting_get("exposure_compensation", now, sizeof(now));
    expect(strcmp(now, "4") == 0, "exposure compensation is back to the saved value");
    expect(mcp_capture_busy == 0, "bracket clears the capture lock");
    mcp_host_failpoint = 0;
    mcp_host_fail_skip = 0;
    {
        int tick;
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        mcp_host_failpoint = 11;
        rpc("{\"jsonrpc\":\"2.0\",\"id\":512,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_bracket\",\"arguments\":{\"ev_offsets\":[-4,4],\"restore\":true},\"_mcp\":{\"op_id\":\"brks\"}}}", json, sizeof(json));
        expect(strstr(json, "\"exposures_confirmed\":1") != NULL, "a bracket confirms only shutter advances");
        expect(strstr(json, "\"state\":\"partial\"") != NULL, "under-confirmed bracket is partial not succeeded");
        expect(strstr(json, "\"restored\":true") != NULL, "a partial shutter bracket still restores exposure");
        mcp_host_failpoint = 0;
    }
}

static void test_capture_file(void)
{
    static char json[MCP_JSON_MAX + 1];
    plat_set_profile(4);
    {
        int left0 = 0, left1 = 0;
        uint64_t free0 = 0, free1 = 0;
        plat_remaining_shots(&left0);
        plat_shooting_free(&free0);
        rpc("{\"jsonrpc\":\"2.0\",\"id\":508,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_capture\",\"arguments\":{},\"_mcp\":{\"op_id\":\"cap1\"}}}", json, sizeof(json));
        plat_remaining_shots(&left1);
        plat_shooting_free(&free1);
        expect(strstr(json, "\"finalized\":true") != NULL, "a saved photo is finalized");
        expect(strstr(json, "\"bytes\":\"7\"") != NULL, "a saved photo reports its size");
        expect(strstr(json, "\"exposure\":\"complete\"") != NULL, "a photo is complete when the shutter count advances");
        expect(left1 == left0 - 1, "a saved photo reduces the remaining-shot counter");
        expect(free1 + 7 == free0, "a saved photo reduces card free space by its size");
    }
    {
        int before = 0, after = 0;
        plat_shutter_count(&before);
        mcp_host_failpoint = 11;
        rpc("{\"jsonrpc\":\"2.0\",\"id\":510,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_capture\",\"arguments\":{},\"_mcp\":{\"op_id\":\"cap3\"}}}", json, sizeof(json));
        plat_shutter_count(&after);
        expect(strstr(json, "\"finalized\":true") != NULL, "a file without a shutter advance is still a file");
        expect(strstr(json, "\"exposure\":\"unconfirmed\"") != NULL, "a photo is unconfirmed when the shutter count stays put");
        expect(strstr(json, "\"state\":\"unconfirmed\"") != NULL, "job state follows the unconfirmed exposure");
        expect(after == before, "the unconfirmed photo does not change the shutter count");
        mcp_host_failpoint = 0;
    }
    mcp_host_failpoint = 9;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":509,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_capture\",\"arguments\":{},\"_mcp\":{\"op_id\":\"cap2\"}}}", json, sizeof(json));
    expect(strstr(json, "OUTCOME_UNKNOWN") != NULL, "a missing photo file is not finalized");
    expect(strstr(json, "\"finalized\":false") != NULL, "the missing photo reports finalized false");
    expect(mcp_capture_busy == 0, "a missing photo clears the capture lock");
    mcp_host_failpoint = 0;
    {
        int tick;
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        nonce_reset();
        rpc("{\"jsonrpc\":\"2.0\",\"id\":511,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_capture\",\"arguments\":{\"timeout_ms\":500},\"_mcp\":{\"op_id\":\"cap4\"}}}", json, sizeof(json));
        expect(strstr(json, "\"finalized\":true") != NULL, "a timed photo is still one shutter");
        expect(strstr(json, "\"timeout_applied\":false") != NULL, "photo timeout does not wait for another shutter");
        expect(strstr(json, "\"waited_ms\":0") != NULL, "photo timeout reports that no wait ran");
    }
}

static void test_burst_partial(void)
{
    char json[2048];
    plat_set_profile(4);
    mcp_host_failpoint = 8;
    mcp_host_fail_skip = 1;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":500,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_burst\",\"arguments\":{\"count\":2},\"_mcp\":{\"op_id\":\"burst1\"}}}", json, sizeof(json));
    expect(strstr(json, "PARTIAL") != NULL, "a burst that loses a later file is partial");
    expect(strstr(json, "\"completed\":1") != NULL, "the earlier burst file is kept");
    expect(strstr(json, "\"not_attempted\":0") != NULL, "no later burst shot is attempted");
    expect(strstr(json, "/DCIM/IMG_") != NULL, "the saved burst path is reported");
    expect(mcp_capture_busy == 0, "burst clears the capture lock");
    mcp_host_failpoint = 8;
    mcp_host_fail_skip = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":499,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_capture\",\"arguments\":{\"autofocus\":false},\"_mcp\":{\"op_id\":\"capdiag\"}}}", json, sizeof(json));
    expect(strstr(json, "OUTCOME_UNKNOWN") != NULL && strstr(json, "\"diag\":\"shutter refused: test failpoint\"") != NULL,
           "an unidentified capture reports which step failed");
    mcp_host_no_shutter_count = 1;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":498,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_capture\",\"arguments\":{\"autofocus\":false},\"_mcp\":{\"op_id\":\"capnocount\"}}}", json, sizeof(json));
    expect(strstr(json, "\"state\":\"succeeded\"") != NULL && strstr(json, "\"shutter_before\":null") != NULL &&
           strstr(json, "shutter counter does not track each shot; the new file") != NULL,
           "without a shutter counter the new file and card evidence confirm the capture");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":496,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_burst\",\"arguments\":{\"count\":2},\"_mcp\":{\"op_id\":\"burstnocount\"}}}", json, sizeof(json));
    expect(strstr(json, "\"state\":\"succeeded\"") != NULL && strstr(json, "\"exposures_confirmed\":null") != NULL,
           "without a shutter counter a burst is confirmed by card evidence");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":497,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_read\",\"arguments\":{\"ids\":[\"shutter_count\"]}}}", json, sizeof(json));
    mcp_host_no_shutter_count = 0;
    expect(strstr(json, "\"value\":null") == NULL && strstr(json, "updates this counter late") != NULL,
           "a lagging shutter counter is still reported, with the lag noted");
    mcp_host_failpoint = 0;
    mcp_host_fail_skip = 0;
    {
        int before = plat_now_ms();
        int after;
        int left0 = 0, left1 = 0;
        uint64_t free0 = 0, free1 = 0;
        plat_remaining_shots(&left0);
        plat_shooting_free(&free0);
        rpc("{\"jsonrpc\":\"2.0\",\"id\":506,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_burst\",\"arguments\":{\"count\":2,\"interval_ms\":500},\"_mcp\":{\"op_id\":\"burst2\"}}}", json, sizeof(json));
        after = plat_now_ms();
        plat_remaining_shots(&left1);
        plat_shooting_free(&free1);
        expect(strstr(json, "\"interval_ms\":500") != NULL, "burst reports the applied interval");
        expect(strstr(json, "\"dropped\":null") != NULL, "unobserved burst drops stay null");
        expect(after - before >= 500, "burst interval is waited");
        expect(strstr(json, "\"exposures_confirmed\":2") != NULL, "a two-shot burst confirms both shutter counts");
        expect(left1 == left0 - 2, "a two-shot burst reduces remaining shots by two");
        expect(free1 + 14 == free0, "a two-shot burst reduces free space by both files");
        {
            int shut0 = 0, shut1 = 0;
            for (before = 0; before < 1001; before++) plat_now_ms();
            plat_shutter_count(&shut0);
            plat_remaining_shots(&left0);
            mcp_host_failpoint = 11;
            rpc("{\"jsonrpc\":\"2.0\",\"id\":511,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_burst\",\"arguments\":{\"count\":2},\"_mcp\":{\"op_id\":\"burst4\"}}}", json, sizeof(json));
            plat_shutter_count(&shut1);
            plat_remaining_shots(&left1);
            expect(strstr(json, "\"exposures_confirmed\":1") != NULL, "a burst confirms only the shots that advanced the shutter");
            expect(strstr(json, "\"state\":\"partial\"") != NULL, "under-confirmed burst is partial not succeeded");
            expect(shut1 == shut0 + 1, "the skipped shutter advance is not counted twice");
            expect(left1 == left0 - 1, "a skipped shutter does not reduce remaining shots");
            {
                const char *jp = strstr(json, "\"job_id\":\"");
                char jid[64];
                char req[320];
                char out[1024];
                int ji = 0;
                expect(jp != NULL, "partial burst returns a job id");
                if (jp) {
                    jp += 10;
                    while (jp[ji] && jp[ji] != '"' && ji + 1 < (int)sizeof(jid)) {
                        jid[ji] = jp[ji];
                        ji++;
                    }
                    jid[ji] = 0;
                    snprintf(req, sizeof(req),
                             "{\"jsonrpc\":\"2.0\",\"id\":513,\"method\":\"tools/call\",\"params\":{\"name\":\"job_cancel\",\"arguments\":{\"job_id\":\"%s\"},\"_mcp\":{\"op_id\":\"jcx1\"}}}",
                             jid);
                    rpc(req, out, sizeof(out));
                    expect(strstr(out, "\"accepted\":false") != NULL, "job_cancel refuses a finished partial burst");
                    expect(strstr(out, "\"state\":\"partial\"") != NULL, "job_cancel leaves partial state alone");
                    snprintf(req, sizeof(req),
                             "{\"jsonrpc\":\"2.0\",\"id\":514,\"method\":\"tools/call\",\"params\":{\"name\":\"job_get\",\"arguments\":{\"job_id\":\"%s\"}}}",
                             jid);
                    rpc(req, out, sizeof(out));
                    expect(strstr(out, "\"state\":\"partial\"") != NULL, "job_get still reports partial after refused cancel");
                }
            }
            mcp_host_failpoint = 0;
        }
        rpc("{\"jsonrpc\":\"2.0\",\"id\":507,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_burst\",\"arguments\":{\"count\":2,\"interval_ms\":10001},\"_mcp\":{\"op_id\":\"burst3\"}}}", json, sizeof(json));
        expect(strstr(json, "OUT_OF_RANGE") != NULL, "a burst interval above 10 seconds is rejected");
    }
}

extern uint32_t fake_movie_block[MCP_MOVIE_WORDS];
extern int fake_movie_pal;
extern int fake_movie_confirm;
extern int fake_movie_pending;
extern int fake_movie_hdr;

static void test_high_frame_rate(void)
{
    extern int fake_hfr, fake_movie_confirm, fake_movie_pending;
    extern uint32_t fake_movie_block[];
    char json[8192];
    fake_hfr = 0; fake_movie_pending = 0; fake_movie_confirm = 1;
    plat_mode_set("photo"); plat_lv_disable();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6200,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"high_frame_rate\",\"value\":\"on\"},\"_mcp\":{\"op_id\":\"hf0\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL && !fake_hfr, "high frame rate is refused outside movie Live View");
    plat_mode_set("video"); plat_lv_enable();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6201,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"high_frame_rate\",\"value\":\"1\"},\"_mcp\":{\"op_id\":\"hf1\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL && !fake_hfr, "high frame rate takes only on or off");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6202,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"high_frame_rate\",\"value\":\"on\"},\"_mcp\":{\"op_id\":\"hf2\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"on\"") != NULL && strstr(json, "confirmed") != NULL && fake_movie_block[2] == 10000, "high frame rate on is confirmed by the delivered format");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6203,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"high_frame_rate\",\"value\":\"off\"},\"_mcp\":{\"op_id\":\"hf3\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"off\"") != NULL && fake_movie_block[1] == 3 && fake_movie_block[2] == 2500, "high frame rate off leaves the 100 fps format");
    fake_movie_confirm = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6204,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"high_frame_rate\",\"value\":\"on\"},\"_mcp\":{\"op_id\":\"hf4\"}}}", json, sizeof(json));
    expect(strstr(json, "OUTCOME_UNKNOWN") != NULL, "an undelivered high frame rate change is reported as unknown");
    fake_hfr = 0; fake_movie_pending = 0; fake_movie_confirm = 1;
    plat_lv_disable(); plat_mode_set("photo");
}

static void test_image_quality(void)
{
    extern int fake_quality_jpeg;
    static const struct { const char *value; int lv; const char *want; int jpeg; const char *what; } c[] = {
        { "raw+large-fine", 1, "\"error\"", 0, "photo quality is refused in Live View" },
        { "large-fine", 0, "UNSUPPORTED", 0, "photo quality takes only the two values that can be put back" },
        { "raw+large-fine", 0, "\"observed\":\"raw+large-fine\"", 1, "photo quality RAW+JPEG is confirmed" },
        { "raw", 0, "\"observed\":\"raw\"", 0, "photo quality RAW is confirmed" },
    };
    char json[8192], req[512];
    fake_quality_jpeg = 0;
    plat_mode_set("photo");
    for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
        if (c[i].lv) plat_lv_enable(); else plat_lv_disable();
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":%u,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"image_quality\",\"value\":\"%s\"},\"_mcp\":{\"op_id\":\"iq%u\"}}}", 6260 + i, c[i].value, i);
        rpc(req, json, sizeof(json));
        expect(strstr(json, c[i].want) != NULL && fake_quality_jpeg == c[i].jpeg, c[i].what);
    }
    plat_lv_disable();
}

static void test_file_destination(void)
{
    extern int fake_card_cf, fake_no_cf;
    static const struct { const char *value; int lv, no_cf; const char *want; int cf; const char *what; } c[] = {
        {"cf", 0, 1, "UNSUPPORTED", 0, "no CF card in"},
        {"CF", 0, 0, "UNSUPPORTED", 0, "card takes only cf or sd"},
        {"1", 0, 0, "UNSUPPORTED", 0, "card takes no numbers"},
        {"cf", 1, 0, "BUSY", 0, "card stays while Live View runs"},
        {"cf", 0, 0, "\"observed\":\"cf\"", 1, "card changes to CF"},
        {"cf", 1, 0, "\"observed\":\"cf\"", 1, "same card is fine in Live View"},
        {"sd", 0, 0, "\"observed\":\"sd\"", 0, "card changes back to SD"},
    };
    char json[8192], req[512];
    plat_mode_set("photo");
    for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
        if (c[i].lv) plat_lv_enable(); else plat_lv_disable();
        fake_no_cf = c[i].no_cf;
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":%u,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"file_destination\",\"value\":\"%s\"},\"_mcp\":{\"op_id\":\"fd%u\"}}}", 6300 + i, c[i].value, i);
        rpc(req, json, sizeof(json));
        expect(strstr(json, c[i].want) != NULL && fake_card_cf == c[i].cf, c[i].what);
    }
    plat_lv_disable();
}

static void test_movie_servo_af(void)
{
    extern int fake_servo;
    char json[8192];
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6248,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_list\",\"arguments\":{\"group\":\"af\"}}}", json, sizeof(json));
    expect(strstr(json, "\"key\":\"movie_servo_af\"") && strstr(json, "\"writable\":true"), "advertise Movie Servo AF setter");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6249,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_list\",\"arguments\":{\"group\":\"card\"}}}", json, sizeof(json));
    expect(strstr(json, "\"key\":\"file_destination\"") && strstr(json, "\"writable\":true"), "advertise recording card setter");
    fake_servo = 1;
    plat_mode_set("photo"); plat_lv_disable();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6250,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_servo_af\",\"value\":\"off\"},\"_mcp\":{\"op_id\":\"sv0\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL && fake_servo, "movie servo AF is refused outside movie Live View");
    plat_mode_set("video"); plat_lv_enable();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6251,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_servo_af\",\"value\":\"0\"},\"_mcp\":{\"op_id\":\"sv1\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL && fake_servo, "movie servo AF takes only on or off");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6252,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_servo_af\",\"value\":\"off\"},\"_mcp\":{\"op_id\":\"sv2\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"off\"") != NULL && !fake_servo, "movie servo AF off is confirmed");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6253,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_servo_af\",\"value\":\"on\"},\"_mcp\":{\"op_id\":\"sv3\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"on\"") != NULL && fake_servo, "movie servo AF comes back on");
    plat_lv_disable(); plat_mode_set("photo");
}

static void test_movie_format(void)
{
    static const char *names[] = {
        "4k-29.97-mjpeg", "4k-25-mjpeg", "4k-24-mjpeg", "4k-23.98-mjpeg",
        "fhd-59.94-all-i", "fhd-59.94-ipb", "fhd-50-all-i", "fhd-50-ipb",
        "fhd-29.97-all-i", "fhd-29.97-ipb", "fhd-25-all-i", "fhd-25-ipb",
        "fhd-24-all-i", "fhd-24-ipb", "fhd-23.98-all-i", "fhd-23.98-ipb"
    };
    const uint32_t start[MCP_MOVIE_WORDS] = {0, 3, 2500, 1, 0, 4, 0, 0};
    uint32_t cur[MCP_MOVIE_WORDS], next[MCP_MOVIE_WORDS];
    char name[48], json[4096];
    int i, ok = 1;
    const uint32_t ntsc[MCP_MOVIE_WORDS] = {0, 3, 2997, 1, 0, 4, 0, 0};
    const uint32_t p24[MCP_MOVIE_WORDS] = {0, 3, 2400, 1, 0, 4, 0, 0};
    for (i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++) {
        int pal = strstr(names[i], "-25-") || strstr(names[i], "-50-");
        const uint32_t *from = strstr(names[i], "-24-") ? p24 : pal ? start : ntsc;
        if (mcp_movie_format_apply(names[i], from, pal, next) < 0 ||
            mcp_movie_format_name(next, name, sizeof(name)) < 0 || strcmp(name, names[i]) != 0) ok = 0;
    }
    expect(ok, "every movie format round-trips through its block");
    expect(mcp_movie_format_apply("fhd-29.97-ipb", ntsc, 0, next) == 0 &&
           next[1] == 0 && next[2] == 2997 && next[3] == 15 && next[5] == 3,
           "FHD 29.97 IPB uses Canon's GOP of 15");
    memcpy(cur, start, sizeof(cur));
    expect(mcp_movie_format_apply("fhd-29.97-all-i", cur, 1, next) < 0, "PAL refuses an NTSC rate");
    expect(mcp_movie_format_apply("fhd-25-all-i", ntsc, 0, next) < 0, "NTSC refuses a PAL rate");
    expect(mcp_movie_format_apply("fhd-25-all-i", cur, 0, next) < 0, "a PAL block is refused when the system is NTSC");
    expect(mcp_movie_format_apply("4k-24-mjpeg", cur, 1, next) < 0 && mcp_movie_format_apply("fhd-24-ipb", ntsc, 0, next) < 0,
           "24.00p is not entered from another rate");
    expect(mcp_movie_format_apply("fhd-24-ipb", p24, 0, next) == 0 && mcp_movie_format_apply("fhd-24-all-i", p24, 1, next) == 0,
           "24.00p rows stay reachable from 24.00p in both systems");
    expect(mcp_movie_format_apply("fhd-25-ipb", p24, 1, next) < 0, "24.00p is not left through this setting");
    expect(mcp_movie_format_apply("hd-119.88-all-i", cur, 0, next) < 0, "unverified HD formats are refused");
    {
        const uint32_t hd[MCP_MOVIE_WORDS] = {0, 1, 11988, 1, 0, 1, 0, 0};
        const uint32_t odd[MCP_MOVIE_WORDS] = {0, 3, 2500, 12, 0, 4, 0, 0};
        expect(mcp_movie_format_apply("fhd-59.94-all-i", hd, 0, next) < 0, "an HD high frame rate block is not rewritten");
        expect(mcp_movie_format_apply("fhd-25-ipb", odd, 1, next) < 0, "an unlisted 4K block is not rewritten");
        expect(mcp_movie_format_name(start, name, 39) < 0, "names need a 40-byte buffer");
    }
    expect(mcp_movie_format_apply("4k-25-ipb", cur, 1, next) < 0, "4K is MJPEG only");
    cur[0] = 14;
    expect(mcp_movie_format_apply("fhd-25-ipb", cur, 1, next) < 0, "HDR movie blocks are not rewritten");
    cur[0] = 0;
    cur[6] = 1;
    expect(mcp_movie_format_apply("fhd-25-ipb", cur, 1, next) < 0, "MP4 blocks are not rewritten");
    {
        const uint32_t hdr[MCP_MOVIE_WORDS] = {14, 0, 2997, 15, 0, 3, 0, 0};
        expect(mcp_movie_format_name(hdr, name, sizeof(name)) == 0 && strcmp(name, "raw:14,0,2997,15,0,3,0,0") == 0,
               "an unlisted block is reported as raw words");
    }

    memcpy(fake_movie_block, start, sizeof(fake_movie_block));
    fake_movie_pal = 1;
    fake_movie_confirm = 1;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6100,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_list\",\"arguments\":{\"group\":\"movie\"}}}", json, sizeof(json));
    expect(strstr(json, "\"key\":\"movie_format\"") != NULL && strstr(json, "\"unit\":\"format\"") != NULL &&
           strstr(json, "\"persistence\":\"canon-property\"") != NULL && strstr(json, "\"writable\":true") != NULL,
           "movie format is listed as a writable Canon property");
    plat_lv_enable();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6101,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_format\",\"value\":\"fhd-25-all-i\"},\"_mcp\":{\"op_id\":\"mf0\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL && fake_movie_block[1] == 3, "movie format is refused in stills Live View");
    plat_lv_disable();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6102,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_format\",\"value\":\"fhd-25-all-i\"},\"_mcp\":{\"op_id\":\"mf1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"fhd-25-all-i\"") != NULL && strstr(json, "confirmed") != NULL,
           "4K to FHD 25 ALL-I is confirmed in stills mode with Live View off");
    expect(fake_movie_block[1] == 0 && fake_movie_block[2] == 2500 && fake_movie_block[3] == 1 && fake_movie_block[5] == 1,
           "the fake block holds FHD 25 ALL-I");
    plat_mode_set("video");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6113,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_format\",\"value\":\"fhd-25-ipb\"},\"_mcp\":{\"op_id\":\"mf11\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL && fake_movie_block[5] == 1, "movie format is refused in movie mode without Live View");
    plat_lv_enable();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6103,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_format\",\"value\":\"fhd-29.97-ipb\"},\"_mcp\":{\"op_id\":\"mf2\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL && strstr(json, "not_applied") != NULL, "an NTSC rate is refused in PAL");
    fake_movie_confirm = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6104,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_format\",\"value\":\"fhd-50-ipb\"},\"_mcp\":{\"op_id\":\"mf3\"}}}", json, sizeof(json));
    expect(strstr(json, "OUTCOME_UNKNOWN") != NULL && strstr(json, "\"unknown\"") != NULL,
           "an unconfirmed movie format change is reported as unknown");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6106,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_format\",\"value\":\"fhd-25-ipb\"},\"_mcp\":{\"op_id\":\"mf4\"}}}", json, sizeof(json));
    expect(strstr(json, "\"BUSY\"") != NULL && strstr(json, "not_applied") != NULL,
           "a change is busy while an earlier one is undelivered");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6107,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"best_effort\",\"changes\":[{\"key\":\"movie_format\",\"value\":\"fhd-25-ipb\"}]},\"_mcp\":{\"op_id\":\"mf5\"}}}", json, sizeof(json));
    expect(strstr(json, "\"code\":\"BUSY\"") != NULL && strstr(json, "\"retryable\":true") != NULL &&
           strstr(json, "\"status\":\"busy\"") != NULL && strstr(json, "\"outcome\":\"not_applied\"") != NULL,
           "a busy batch is retryable and not applied");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6109,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_format\",\"value\":\"hd-119.88-all-i\"},\"_mcp\":{\"op_id\":\"mf7\"}}}", json, sizeof(json));
    expect(strstr(json, "BUSY") == NULL && strstr(json, "not_applied") != NULL,
           "an invalid movie format is refused, not busy");
    {
        char iso0[16], iso1[16];
        plat_setting_get("iso", iso0, sizeof(iso0));
        rpc("{\"jsonrpc\":\"2.0\",\"id\":6110,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"rollback_on_failure\",\"changes\":[{\"key\":\"iso\",\"value\":\"3200\"},{\"key\":\"movie_format\",\"value\":\"fhd-25-ipb\"}]},\"_mcp\":{\"op_id\":\"mf8\"}}}", json, sizeof(json));
        plat_setting_get("iso", iso1, sizeof(iso1));
        expect(strstr(json, "PARTIAL") != NULL && strstr(json, "\"rolled_back\":true") != NULL &&
               strstr(json, "\"outcome\":\"partially_applied\"") != NULL && strcmp(iso0, iso1) == 0,
               "a busy key does not spoil the rollback of earlier keys");
    }
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6112,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"best_effort\",\"changes\":[{\"key\":\"movie_format\",\"value\":\"fhd-25-ipb\"},{\"key\":\"iso\",\"value\":\"999999\"}]},\"_mcp\":{\"op_id\":\"mf10\"}}}", json, sizeof(json));
    expect(strstr(json, "\"code\":\"PARTIAL\"") != NULL && strstr(json, "\"outcome\":\"not_applied\"") != NULL,
           "a batch with a refused key is not reported as merely busy");
    fake_movie_pending = 0;
    fake_movie_hdr = 1;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6111,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"movie_format\",\"value\":\"fhd-25-ipb\"},\"_mcp\":{\"op_id\":\"mf9\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL && strstr(json, "not_applied") != NULL,
           "movie format is refused while HDR is set");
    fake_movie_hdr = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6108,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"best_effort\",\"changes\":[{\"key\":\"movie_format\",\"value\":\"fhd-50-all-i\"}]},\"_mcp\":{\"op_id\":\"mf6\"}}}", json, sizeof(json));
    expect(strstr(json, "\"status\":\"unknown\"") != NULL && strstr(json, "\"outcome\":\"unknown\"") != NULL,
           "an unconfirmed batch change keeps the unknown outcome");
    fake_movie_pending = 0;
    fake_movie_confirm = 1;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6105,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"movie_format\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"fhd-25-all-i\"") != NULL, "movie format get reads the block");
    plat_lv_disable();
    plat_mode_set("photo");
    memcpy(fake_movie_block, start, sizeof(fake_movie_block));
}

static void test_mode_get(void)
{
    char json[8192];
    const char *p, *end;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":499,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_mode_get\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"mode\":\"photo\"") != NULL, "mode get reports photo or video");
    expect(strstr(json, "\"exposure\":\"M\"") != NULL, "fake exposure mode is M");
    expect(strstr(json, "\"selector\":\"photo\"") != NULL, "fake selector follows the mode");
    expect(strstr(json, "\"selector_reason\":null") != NULL, "a known selector has no missing-observation reason");
    /* Fake backend implements mode_set; capabilities must not call it unavailable. */
    plat_set_writes_unlocked(1);
    plat_set_profile(1);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":1499,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_capabilities\",\"arguments\":{\"cursor\":\"30\",\"limit\":16}}}", json, sizeof(json));
    p = strstr(json, "\"name\":\"camera_mode_set\"");
    expect(p != NULL, "capabilities lists camera_mode_set");
    end = p ? strstr(p, "},{") : NULL;
    expect(p && strstr(p, "\"available_now\":true") != NULL && (!end || strstr(p, "\"available_now\":true") < end),
           "fake marks camera_mode_set available_now");
    expect(p && (strstr(p, "\"maturity\":\"experimental\"") != NULL) && (!end || strstr(p, "\"maturity\":\"experimental\"") < end),
           "fake marks camera_mode_set experimental, not unavailable");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":1500,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_mode_set\",\"arguments\":{\"mode\":\"video\"},\"_mcp\":{\"op_id\":\"modev1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"state\":\"succeeded\"") != NULL && strstr(json, "\"effective\":\"video\"") != NULL,
           "fake camera_mode_set switches to video");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":1501,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_mode_set\",\"arguments\":{\"mode\":\"photo\"},\"_mcp\":{\"op_id\":\"modep1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"effective\":\"photo\"") != NULL, "fake camera_mode_set restores photo");
}

static void test_display_state(void)
{
    char json[1024];
    plat_display_set(0);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":497,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_state\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"display\":false") != NULL, "camera state reports the display off");
    plat_display_set(1);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":498,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_state\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"display\":true") != NULL, "camera state reports the display on");
}

static void test_video_status(void)
{
    char json[1024];
    int i;
    plat_video_stop();
    mcp_recording_owned = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":495,\"method\":\"tools/call\",\"params\":{\"name\":\"video_status\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"state\":\"idle\"") != NULL, "video status is idle before a recording");
    expect(strstr(json, "\"elapsed_ms\":null") != NULL, "idle video has no elapsed time");
    {
        uint64_t freeb = 0;
        char mark[64];
        plat_shooting_free(&freeb);
        snprintf(mark, sizeof(mark), "\"free_bytes\":\"%llu\"", (unsigned long long)freeb);
        expect(strstr(json, mark) != NULL, "video status includes shooting-card free space");
    }
    expect(strstr(json, "frames, drops and recorded bytes are not observed") != NULL, "unobserved recording counters stay unexplained only by the reason");
    plat_video_start();
    mcp_recording_owned = 1;
    mcp_video_start_ms = plat_now_ms();
    for (i = 0; i < 5; i++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":496,\"method\":\"tools/call\",\"params\":{\"name\":\"video_status\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"state\":\"recording\"") != NULL, "video status follows an owned recording");
    expect(strstr(json, "\"elapsed_ms\":null") == NULL, "an owned recording has elapsed time");
    plat_video_stop();
    mcp_recording_owned = 0;
    plat_set_profile(4);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":497,\"method\":\"tools/call\",\"params\":{\"name\":\"video_start\",\"arguments\":{\"backend\":\"canon\",\"max_duration_s\":3601},\"_mcp\":{\"op_id\":\"vmax\"}}}", json, sizeof(json));
    expect(strstr(json, "OUT_OF_RANGE") != NULL, "a recording limit above one hour is rejected");
    expect(!plat_is_recording(), "a rejected limit does not start recording");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":498,\"method\":\"tools/call\",\"params\":{\"name\":\"video_start\",\"arguments\":{\"backend\":\"canon\",\"max_duration_s\":2},\"_mcp\":{\"op_id\":\"vstart\"}}}", json, sizeof(json));
    expect(strstr(json, "\"recording_id\":\"rec-1\"") != NULL, "recording start returns the MCP recording id");
    expect(strstr(json, "\"max_duration_s\":2") != NULL, "recording start reports the accepted limit");
    {
        uint64_t free0 = 0, free1 = 0;
        plat_shooting_free(&free0);
        rpc("{\"jsonrpc\":\"2.0\",\"id\":499,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"vstop2\"}}}", json, sizeof(json));
        plat_shooting_free(&free1);
        expect(strstr(json, "\"finalized\":true") != NULL, "a stopped recording is finalized when the clip is on the card");
        expect(strstr(json, "\"bytes\":\"7\"") != NULL, "the fake clip reports its size");
        expect(free1 + 7 == free0, "stopping a recording reduces free space by the clip size");
    }
    expect(!plat_is_recording(), "video stop ends the recording");
    for (i = 0; i < 1001; i++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":489,\"method\":\"tools/call\",\"params\":{\"name\":\"video_start\",\"arguments\":{\"backend\":\"canon\",\"max_duration_s\":2},\"_mcp\":{\"op_id\":\"vstart2\"}}}", json, sizeof(json));
    mcp_host_failpoint = 10;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":488,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"vstop3\"}}}", json, sizeof(json));
    expect(strstr(json, "OUTCOME_UNKNOWN") != NULL, "a stop without a clip file is outcome-unknown");
    expect(mcp_video_stop_unknown == 1, "missing clip sets the unfinished-stop flag");
    expect(!plat_is_recording(), "a stop without a clip still ends the recording");
    mcp_host_failpoint = 0;
    mcp_video_stop_unknown = 0;
    plat_video_stop();
    mcp_recording_owned = 0;
}

static void test_lv_status(void)
{
    char json[1024];
    int tick;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    plat_lv_disable();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":493,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_status\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"state\":\"off\"") != NULL, "Live View status starts off");
    expect(strstr(json, "\"format\":null") != NULL, "Live View off has no format");
    expect(strstr(json, "\"width\":null") != NULL, "Live View off has no width");
    plat_lv_enable();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":494,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_status\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"state\":\"on\"") != NULL, "Live View status follows enable");
    expect(strstr(json, "\"format\":\"yuv\"") != NULL && strstr(json, "\"pitch\":128") != NULL, "fake Live View names the camera preview format and pitch");
    expect(strstr(json, "\"width\":64") != NULL, "fake Live View reports width");
    expect(strstr(json, "\"height\":48") != NULL, "fake Live View reports height");
    expect(strstr(json, "\"pitch\":128") != NULL && strstr(json, "\"packing\":\"yuv422\"") != NULL, "yuv Live View reports pitch and packing");
    expect(strstr(json, "frame age is not observed") != NULL, "frame age is not invented");
    plat_lv_disable();
}

static void test_stream_timeout(void)
{
    char json[2048];
    char id[64];
    char req[512];
    const char *p;
    int n = 0;
    int tick;
    plat_set_profile(4);
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":490,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_open\",\"arguments\":{},\"_mcp\":{\"op_id\":\"lvopen\"}}}", json, sizeof(json));
    p = strstr(json, "\"stream_id\":\"");
    expect(p != NULL, "preview stream opens");
    if (!p) return;
    p += 13;
    while (*p && *p != '"' && n + 1 < (int)sizeof(id)) id[n++] = *p++;
    id[n] = 0;
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":491,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_next\",\"arguments\":{\"stream_id\":\"%s\",\"after_seq\":5,\"timeout_ms\":500}}}", id);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"timeout\":true") != NULL, "a future preview sequence times out");
    expect(strstr(json, "\"waited_ms\":0") != NULL, "the timeout does not block");
    expect(strstr(json, "\"frame\":null") != NULL, "a future sequence has no frame");
    expect(strstr(json, "not produced by waiting") != NULL, "the timeout explains that waiting does not create a frame");
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":492,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_next\",\"arguments\":{\"stream_id\":\"%s\"}}}", id);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"format\":\"yuv\"") != NULL, "a copied preview names its format");
    expect(strstr(json, "\"pitch\":128") != NULL, "a yuv preview reports its row pitch");
    expect(strstr(json, "\"packing\":\"yuv422\"") != NULL, "a yuv preview reports yuv422 packing");
    for (tick = 0; tick < 501; tick++) plat_now_ms();
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":495,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_next\",\"arguments\":{\"stream_id\":\"%s\",\"timeout_ms\":500}}}", id);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"timeout\":false") != NULL, "a ready preview is not a timeout");
    expect(strstr(json, "\"waited_ms\":0") != NULL, "a ready preview does not wait out timeout_ms");
    expect(strstr(json, "\"format\":\"yuv\"") != NULL, "the ready preview is still copied");
    expect(strstr(json, "\"throttled\":true") == NULL, "a preview after the frame interval is copied");
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":496,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_next\",\"arguments\":{\"stream_id\":\"%s\"}}}", id);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"throttled\":true") != NULL, "a second preview inside the frame interval is not copied");
    expect(strstr(json, "frame interval has not elapsed") != NULL, "the throttle names the frame interval");
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":499,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_next\",\"arguments\":{\"stream_id\":\"%s\",\"timeout_ms\":50}}}", id);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"timeout\":true") != NULL, "a short stream timeout expires inside the frame interval");
    expect(strstr(json, "\"waited_ms\":50") != NULL, "the short stream timeout reports the wait");
    expect(strstr(json, "\"frame\":null") != NULL, "an expired stream timeout has no new frame");
    mcp_host_delay_short = 5;
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":501,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_next\",\"arguments\":{\"stream_id\":\"%s\",\"timeout_ms\":500}}}", id);
    rpc(req, json, sizeof(json));
    mcp_host_delay_short = 0;
    expect(strstr(json, "\"timeout\":false") != NULL, "waiting out the frame interval yields a frame even if the sleep runs short");
    expect(strstr(json, "\"waited_ms\":") != NULL && strstr(json, "\"waited_ms\":0") == NULL, "the successful wait reports a non-zero wait");
    expect(strstr(json, "\"format\":\"yuv\"") != NULL, "the waited preview is copied");
    plat_lv_enable();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":497,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_open\",\"arguments\":{\"max_width\":1},\"_mcp\":{\"op_id\":\"lvsmall\"}}}", json, sizeof(json));
    expect(strstr(json, "larger than the requested maximum") != NULL, "a stream refuses a frame larger than its maximum");
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":498,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_next\",\"arguments\":{\"stream_id\":\"%s\"}}}", id);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "STALE_HANDLE") == NULL, "a refused open leaves the existing stream");
    {
        int used = 0, after = 0, reopened = 0, i;
        char id2[64];
        const char *p2;
        int n2 = 0;
        for (i = 0; i < MCP_HANDLES; i++) if (mcp_handles[i].used) used++;
        rpc("{\"jsonrpc\":\"2.0\",\"id\":488,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_open\",\"arguments\":{},\"_mcp\":{\"op_id\":\"lvreopen\"}}}", json, sizeof(json));
        p2 = strstr(json, "\"stream_id\":\"");
        expect(p2 != NULL, "a second preview open replaces the stream");
        if (p2) {
            p2 += 13;
            while (*p2 && *p2 != '"' && n2 + 1 < (int)sizeof(id2)) id2[n2++] = *p2++;
            id2[n2] = 0;
            expect(strcmp(id, id2) != 0, "a reopened preview uses a new stream id");
        }
        for (i = 0; i < MCP_HANDLES; i++) if (mcp_handles[i].used) reopened++;
        expect(reopened <= used, "reopening a preview does not leak the prior frame handle");
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":499,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_close\",\"arguments\":{\"stream_id\":\"%s\"},\"_mcp\":{\"op_id\":\"lvclose\"}}}", id2[0] ? id2 : id);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "\"closed\":true") != NULL, "preview stream closes");
        for (i = 0; i < MCP_HANDLES; i++) if (mcp_handles[i].used) after++;
        expect(after <= reopened, "closing a preview stream releases its frame handle");
        expect(mcp_stream_active == 0, "closing a preview stream clears the active flag");
    }
    plat_lv_disable();
}

static void test_clock(void)
{
    char json[2048];
    rpc("{\"jsonrpc\":\"2.0\",\"id\":470,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"clock\"]}}}", json, sizeof(json));
    expect(strstr(json, "T") != NULL, "clock reads a local date");
    expect(strstr(json, "\"value\":null") == NULL, "clock value is present");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":471,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"clock\",\"value\":\"2020-01-01T00:00:00\"},\"_mcp\":{\"op_id\":\"clk1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"2020-01-01T00:00:00\"") != NULL && strstr(json, "confirmed") != NULL, "clock set is confirmed");
    {
        static const char *const bad[] = {
            "2019-12-31T23:59:59", "2100-01-01T00:00:00", "2021-02-29T12:00:00", "2024-04-31T12:00:00",
            "2024-01-01T24:00:00", "2024-01-01T00:60:00", "2024-01-01T00:00:60", "2024-1-01T00:00:00",
            "2024-01-01 00:00:00", "2024-01-01T00:00:00Z", "2024-00-10T00:00:00"
        };
        int i, tick;
        for (tick = 0; tick < 1001; tick++) plat_now_ms(); /* stay under 40 calls a second */
        for (i = 0; i < (int)(sizeof(bad) / sizeof(bad[0])); i++) {
            char req[512], label[80];
            snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"clock\",\"value\":\"%s\"},\"_mcp\":{\"op_id\":\"clkbad%d\"}}}", 4710 + i, bad[i], i);
            rpc(req, json, sizeof(json));
            snprintf(label, sizeof(label), "clock refuses %s", bad[i]);
            expect(strstr(json, "UNSUPPORTED") != NULL, label);
        }
    }
    rpc("{\"jsonrpc\":\"2.0\",\"id\":4720,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"clock\",\"value\":\"2024-02-29T23:59:59\"},\"_mcp\":{\"op_id\":\"clk2\"}}}", json, sizeof(json));
    expect(strstr(json, "\"observed\":\"2024-02-29T23:59:59\"") != NULL, "clock takes a leap day");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":4721,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"clock\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"2024-02-29T23:59:59\"") != NULL, "clock reads back the set time");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":472,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_read\",\"arguments\":{\"ids\":[\"clock_unix\"]}}}", json, sizeof(json));
    expect(strstr(json, "clock_unix") != NULL, "clock sensor is listed in the sample");
    expect(strstr(json, "\"quality\":\"measured\"") != NULL, "clock sensor uses the RTC");
    expect(strstr(json, "no timezone") != NULL, "clock sensor states it has no timezone");
}

static void test_nonce_kept(void)
{
    char json[8192];
    int i;
    plat_set_writes_unlocked(1);
    plat_set_profile(1);
    for (i = 0; i < 1001; i++) plat_now_ms();
    nonce_reset();
    for (i = 0; i < MCP_NONCE; i++) {
        mcp_nonces[i].used = 1;
        mcp_nonces[i].op_id[0] = 'p';
        mcp_nonces[i].op_id[1] = (char)('0' + (i / 10));
        mcp_nonces[i].op_id[2] = (char)('0' + (i % 10));
        mcp_nonces[i].tool = "fs_mkdir";
    }
    mcp_nonces[MCP_NONCE - 1].used = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":240,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/NKEEP\"},\"_mcp\":{\"op_id\":\"nkeep\"}}}", json, sizeof(json));
    expect(strstr(json, "\"created\"") != NULL, "last nonce slot still runs");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":241,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/NNEW\"},\"_mcp\":{\"op_id\":\"nnew\"}}}", json, sizeof(json));
    expect(strstr(json, "\"created\"") != NULL, "a full nonce cache drops its oldest entry and runs the mutation");
    for (i = 0; i < MCP_NONCE; i++) expect(!mcp_nonces[i].used || strcmp(mcp_nonces[i].op_id, "p00") != 0, "the oldest op_id is evicted");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":242,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/NKEEP\"},\"_mcp\":{\"op_id\":\"nkeep\"}}}", json, sizeof(json));
    expect(strstr(json, "\"created\"") != NULL, "replay returns the first mkdir result");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":243,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/NNEW\"},\"_mcp\":{\"op_id\":\"nnew\"}}}", json, sizeof(json));
    expect(strstr(json, "\"created\"") != NULL, "the newest op_id replays after eviction");
    for (i = 0; i < 2 * MCP_NONCE; i++) {
        char req[256];
        int t;
        for (t = 0; t < 100; t++) plat_now_ms();
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/NNEW\"},\"_mcp\":{\"op_id\":\"nl%02d\"}}}", 300 + i, i);
        rpc(req, json, sizeof(json));
        if (!strstr(json, "\"structuredContent\"") || strstr(json, "BUSY")) break;
    }
    expect(i == 2 * MCP_NONCE, "a lease keeps accepting mutations past the cache size");
    {
        int kept = 0, stale = 0, j;
        for (j = 0; j < MCP_NONCE; j++) {
            if (!mcp_nonces[j].used || strncmp(mcp_nonces[j].op_id, "nl", 2) != 0) continue;
            if (atoi(mcp_nonces[j].op_id + 2) >= MCP_NONCE) kept++;
            else stale++;
        }
        expect(kept == MCP_NONCE && stale == 0, "the cache keeps exactly the newest op_ids");
    }
    for (i = 0; i < 1001; i++) plat_now_ms();
    plat_fs_remove("B:/NNEW");
    plat_fs_remove("B:/NKEEP");
    nonce_reset();
}

static void test_handle_storage(void)
{
    mcp_handle *h = mcp_handle_alloc(3);
    expect(h && !mcp_handle_bytes(h) && mcp_handle_cap(h) == 0, "unused transfer has no payload");
    expect(mcp_handle_ensure_blob(h, 17) == 0 && mcp_handle_cap(h) == 17, "allocate requested bytes");
    memset(h->blob, 0x5a, 17);
    mcp_host_failpoint = 7;
    mcp_host_fail_skip = 0;
    expect(mcp_handle_ensure_blob(h, MCP_STAGE_MAX) < 0 &&
           mcp_handle_cap(h) == 17 && h->blob[16] == 0x5a, "allocation failure preserves payload");
    expect(mcp_handle_ensure_blob(h, MCP_STAGE_MAX) == 0 &&
           mcp_handle_cap(h) == MCP_STAGE_MAX && h->blob[16] == 0x5a, "transfer grows to existing limit");
    mcp_handle_release(h);
    expect(!h->used && !h->blob && !h->blob_cap, "release clears payload ownership");
}

static void test_replay_allocation_failure(void)
{
    mcp_err err;
    char json[4096];
    nonce_reset();
    plat_set_writes_unlocked(1);
    plat_set_profile(1);
    mcp_host_failpoint = 7;
    mcp_host_fail_skip = 0;
    const char *request =
        "{\"jsonrpc\":\"2.0\",\"id\":240,\"method\":\"tools/call\",\"params\":{"
        "\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/LOWMEM\"},"
        "\"_mcp\":{\"op_id\":\"lowmem\"}}}";
    rpc(request, json, sizeof(json));
    expect(strstr(json, "\"created\"") != NULL, "mutation completes with emergency replay storage");
    char original[sizeof(json)];
    strcpy(original, json);
    mcp_host_failpoint = 7;
    expect(nonce_reserve("another", &err) < 0 && strcmp(err.code, "BUSY") == 0,
           "memory pressure prevents another mutation from displacing the reply");
    rpc(request, json, sizeof(json));
    expect(strcmp(json, original) == 0, "retry returns the original response under pressure");
    expect(nonce_reserve("another", &err) == 0, "storage recovers after allocation failure");
    rpc(request, json, sizeof(json));
    expect(strcmp(json, original) == 0, "relocated reply remains replayable");
    nonce_reset();
}

static void test_journal_restore(void)
{
    char rec[80];
    uint8_t gotb[8];
    uint32_t got = 0;
    plat_host_reset_fs();
    plat_fs_mkdir("B:/MCPSTG");
    plat_fs_write_all("B:/MCPSTG/B7", (const uint8_t *)"OLD", 3);
    memset(rec, 0, sizeof(rec));
    memcpy(rec, "B:/DCIM/GONE", 12);
    memcpy(rec + 13, "B:/MCPSTG/B7", 13);
    plat_fs_write_all("B:/MCPJRN", (const uint8_t *)rec, 28);
    mcp_fs_recover();
    expect(plat_fs_read("B:/DCIM/GONE", 0, gotb, 3, &got) == 0 && got == 3 && memcmp(gotb, "OLD", 3) == 0, "named backup restores its target");
    expect(!plat_fs_exists("B:/MCPJRN"), "named journal is consumed");
    plat_fs_mkdir("B:/MCPSTG");
    plat_fs_write_all("B:/MCPSTG/BAK", (const uint8_t *)"LEG", 3);
    plat_fs_write_all("B:/MCPJRN", (const uint8_t *)"B:/DCIM/OLDJ", 13);
    mcp_fs_recover();
    got = 0;
    expect(plat_fs_read("B:/DCIM/OLDJ", 0, gotb, 3, &got) == 0 && got == 3 && memcmp(gotb, "LEG", 3) == 0, "old journal still uses MCPSTG/BAK");
    plat_fs_mkdir("B:/MCPSTG");
    plat_fs_mkdir("B:/MCPJRN");
    plat_fs_write_all("B:/MCPSTG/B1", (const uint8_t *)"ONE", 3);
    plat_fs_write_all("B:/MCPSTG/B2", (const uint8_t *)"TWO", 3);
    memset(rec, 0, sizeof(rec));
    memcpy(rec, "B:/DCIM/A1", 10);
    memcpy(rec + 11, "B:/MCPSTG/B1", 12);
    plat_fs_write_all("B:/MCPJRN/J1", (const uint8_t *)rec, 24);
    memset(rec, 0, sizeof(rec));
    memcpy(rec, "B:/DCIM/A2", 10);
    memcpy(rec + 11, "B:/MCPSTG/B2", 12);
    plat_fs_write_all("B:/MCPJRN/J2", (const uint8_t *)rec, 24);
    memset(rec, 0, sizeof(rec));
    memcpy(rec, "B:/DCIM/TORN", 12);
    memcpy(rec + 13, "B:/MCPSTG/BT", 13);
    plat_fs_write_all("B:/MCPSTG/BT", (const uint8_t *)"BAD", 3);
    plat_fs_write_all("B:/MCPJRN/JT", (const uint8_t *)rec, 25);
    mcp_fs_recover();
    got = 0;
    expect(plat_fs_read("B:/DCIM/A1", 0, gotb, 3, &got) == 0 && got == 3 && memcmp(gotb, "ONE", 3) == 0, "first journal record restores");
    got = 0;
    expect(plat_fs_read("B:/DCIM/A2", 0, gotb, 3, &got) == 0 && got == 3 && memcmp(gotb, "TWO", 3) == 0, "second journal record restores");
    expect(!plat_fs_exists("B:/DCIM/TORN"), "torn journal is not applied");
    expect(plat_fs_exists("B:/MCPJRN/JT"), "torn journal is kept");
    memset(rec, 0, sizeof(rec));
    memcpy(rec, "B:/DCIM/STUCK", 13);
    plat_fs_write_all("B:/MCPJRN/S1", (const uint8_t *)rec, 14);
    plat_fs_write_all("B:/MCPJRN/S2", (const uint8_t *)rec, 14);
    memset(rec, 0, sizeof(rec));
    memcpy(rec, "B:/DCIM/LATE", 12);
    memcpy(rec + 13, "B:/MCPSTG/BL", 12);
    plat_fs_write_all("B:/MCPSTG/BL", (const uint8_t *)"LATE", 4);
    plat_fs_write_all("B:/MCPJRN/JG", (const uint8_t *)rec, 26);
    mcp_fs_recover();
    got = 0;
    expect(plat_fs_read("B:/DCIM/LATE", 0, gotb, 4, &got) == 0 && got == 4 && memcmp(gotb, "LATE", 4) == 0, "later journal is applied after stuck records");
    expect(plat_fs_exists("B:/MCPJRN/S1") && plat_fs_exists("B:/MCPJRN/S2"), "stuck journals remain");
    plat_fs_mkdir("B:/MCPSTG");
    plat_fs_mkdir("B:/MCPJRN");
    plat_fs_write_all("B:/DCIM/BOTH", (const uint8_t *)"NEW", 3);
    plat_fs_write_all("B:/MCPSTG/BX", (const uint8_t *)"OLD", 3);
    memset(rec, 0, sizeof(rec));
    memcpy(rec, "B:/DCIM/BOTH", 12);
    memcpy(rec + 13, "B:/MCPSTG/BX", 12);
    plat_fs_write_all("B:/MCPJRN/JB", (const uint8_t *)rec, 26);
    mcp_fs_recover();
    got = 0;
    expect(plat_fs_read("B:/DCIM/BOTH", 0, gotb, 3, &got) == 0 && got == 3 && memcmp(gotb, "NEW", 3) == 0, "both-present keep the target");
    expect(plat_fs_exists("B:/MCPSTG/BX"), "both-present keep the backup");
    expect(plat_fs_exists("B:/MCPJRN/JB"), "both-present keep the journal");
    memset(rec, 0, sizeof(rec));
    memcpy(rec, "B:/DCIM/PROT", 12);
    memcpy(rec + 13, "B:/ML/MODULES/x", 15);
    plat_fs_write_all("B:/MCPJRN/JP", (const uint8_t *)rec, 29);
    mcp_fs_recover();
    expect(plat_fs_exists("B:/MCPJRN/JP"), "a non-staging backup path is not applied");
}

static void test_review_fixes(void)
{
    char json[2048];
    char etag[80];
    char args[320];
    char grant[96];
    char req[640];
    uint8_t body[32];
    uint8_t gotb[8];
    uint8_t frame[128 * 3 + 5];
    uint32_t got = 0;
    const char *p;
    const char *end;
    int i, len = 0, w = 0, h = 0, trunc = 0, pitch = 0;
    char fmt[8];
    plat_set_profile(4);
    plat_set_writes_unlocked(1);
    mcp_host_failpoint = 0;
    for (i = 0; i < 32; i++) body[i] = (uint8_t)(i + 1);
    plat_fs_write_all("B:/DCIM/ETAG.BIN", body, 32);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":301,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_stat\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/ETAG.BIN\"}}}", json, sizeof(json));
    p = strstr(json, "\"etag\":\"");
    expect(p != NULL, "etag present before edit");
    if (!p) return;
    p += 8;
    end = strchr(p, '"');
    expect(end != NULL && (int)(end - p) < (int)sizeof(etag), "etag length");
    if (!end || (int)(end - p) >= (int)sizeof(etag)) return;
    memcpy(etag, p, (size_t)(end - p));
    etag[end - p] = 0;
    body[20] = 0x5a;
    plat_fs_write_all("B:/DCIM/ETAG.BIN", body, 32);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":302,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_stat\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/ETAG.BIN\"}}}", json, sizeof(json));
    expect(strstr(json, etag) == NULL, "etag changes when a byte past the old prefix changes");
    plat_fs_write_all("B:/DCIM/SRC.BIN", (const uint8_t *)"SRC", 3);
    plat_fs_write_all("B:/DCIM/DST.BIN", (const uint8_t *)"DSTDATA", 7);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":303,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_stat\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/SRC.BIN\"}}}", json, sizeof(json));
    p = strstr(json, "\"etag\":\"");
    expect(p != NULL, "source etag");
    if (!p) return;
    p += 8;
    end = strchr(p, '"');
    if (!end || (int)(end - p) >= (int)sizeof(etag)) return;
    memcpy(etag, p, (size_t)(end - p));
    etag[end - p] = 0;
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/SRC.BIN\",\"new_path\":\"/DCIM/DST.BIN\",\"overwrite\":true,\"expected_etag\":\"%s\"}", etag);
    make_grant("ren1", "fs_rename", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":304,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_rename\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"ren1\",\"grant\":\"%s\"}}}", args, grant);
    mcp_host_failpoint = 1;
    rpc(req, json, sizeof(json));
    expect(strstr(json, "injected interruption") != NULL, "overwrite can be interrupted after the destination is preserved");
    expect(!plat_fs_exists("B:/DCIM/DST.BIN"), "interrupted overwrite leaves the destination missing");
    mcp_fs_recover();
    got = 0;
    expect(plat_fs_read("B:/DCIM/DST.BIN", 0, gotb, 7, &got) == 0 && got == 7 && memcmp(gotb, "DSTDATA", 7) == 0, "journal restores the overwritten destination");
    fmt[0] = 0;
    expect(plat_lv_frame(frame, 4, &len, &w, &h, fmt, (int)sizeof(fmt), &trunc, &pitch) < 0, "a buffer shorter than one row is refused");
    expect(plat_lv_frame(frame, 128 * 3 + 5, &len, &w, &h, fmt, (int)sizeof(fmt), &trunc, &pitch) == 0, "short frame copies whole rows");
    expect(trunc == 1 && w == 64 && h == 3 && len == 384 && pitch == 128, "short live view buffer is marked truncated");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":305,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_stat\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/ETAG.BIN\"}}}", json, sizeof(json));
    p = strstr(json, "\"etag\":\"");
    expect(p != NULL, "stat etag");
    if (p) {
        char list[4096];
        p += 8;
        end = strchr(p, '"');
        if (end && (int)(end - p) < (int)sizeof(etag)) {
            memcpy(etag, p, (size_t)(end - p));
            etag[end - p] = 0;
            rpc("{\"jsonrpc\":\"2.0\",\"id\":306,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM\"}}}", list, sizeof(list));
            expect(strstr(list, etag) != NULL, "list etag matches stat etag");
        }
    }
    plat_setting_set("exposure_compensation", "4");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":307,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_bracket\",\"arguments\":{\"ev_offsets\":[1],\"restore\":true},\"_mcp\":{\"op_id\":\"brk1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"restored\":true") != NULL, "bracket reports a completed restore");
    {
        char now[16];
        now[0] = 0;
        plat_setting_get("exposure_compensation", now, sizeof(now));
        expect(strcmp(now, "4") == 0, "bracket offset is added and then restored");
    }
    {
        int before = 0, after = 0, tick;
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        nonce_reset();
        plat_shutter_count(&before);
        rpc("{\"jsonrpc\":\"2.0\",\"id\":310,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_bracket\",\"arguments\":{\"ev_offsets\":[999999999999],\"restore\":true},\"_mcp\":{\"op_id\":\"brkhuge\"}}}", json, sizeof(json));
        expect(strstr(json, "OUT_OF_RANGE") != NULL, "a huge bracket offset is rejected");
        plat_shutter_count(&after);
        expect(after == before, "a huge bracket offset does not release the shutter");
        rpc("{\"jsonrpc\":\"2.0\",\"id\":311,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_bracket\",\"arguments\":{\"ev_offsets\":[1,1,1,1,1,1,1,1,1,1],\"restore\":true},\"_mcp\":{\"op_id\":\"brk10\"}}}", json, sizeof(json));
        expect(strstr(json, "array exceeds maxItems") != NULL, "a tenth bracket offset is rejected");
        plat_shutter_count(&after);
        expect(after == before, "an oversized bracket does not release the shutter");
    }
    rpc("{\"jsonrpc\":\"2.0\",\"id\":308,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_frame\",\"arguments\":{\"format\":\"jpeg\"}}}", json, sizeof(json));
    expect(strstr(json, "only yuv") != NULL, "jpeg live view is not claimed");
    {
        const char *raw_args = "{\"source\":\"photo_raw\"}";
        make_grant("raw1", "raw_snapshot", raw_args, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":309,\"method\":\"tools/call\",\"params\":{\"name\":\"raw_snapshot\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"raw1\",\"grant\":\"%s\"}}}", raw_args, grant);
        rpc(req, json, sizeof(json));
    }
    expect(strstr(json, "photo RAW is not mapped") != NULL, "photo raw is not a live view buffer");
    {
        const char *raw_args = "{\"source\":\"liveview_raw\"}";
        make_grant("raw2", "raw_snapshot", raw_args, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":311,\"method\":\"tools/call\",\"params\":{\"name\":\"raw_snapshot\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"raw2\",\"grant\":\"%s\"}}}", raw_args, grant);
        rpc(req, json, sizeof(json));
    }
    expect(strstr(json, "\"bits_per_pixel\":14") != NULL, "live view raw reports bit depth");
    expect(strstr(json, "\"black_level\":null") != NULL, "unknown black level stays null");
    expect(strstr(json, "\"white_level\":null") != NULL, "unknown white level stays null");
    expect(strstr(json, "\"cfa_pattern\":null") != NULL, "unknown Bayer pattern stays null");
    expect(strstr(json, "\"active_area\":null") != NULL, "unknown active area stays null");
    {
        extern int fake_playback;
        const char *raw_args = "{\"source\":\"liveview_raw\"}";
        int k, raws = 0;
        uint32_t cap = 0;
        make_grant("raw3", "raw_snapshot", raw_args, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":312,\"method\":\"tools/call\",\"params\":{\"name\":\"raw_snapshot\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"raw3\",\"grant\":\"%s\"}}}", raw_args, grant);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "\"object_id\"") != NULL, "a second raw snapshot succeeds");
        for (k = 0; k < MCP_HANDLES; k++)
            if (mcp_handles[k].used && mcp_handles[k].kind == 5) { raws++; cap = mcp_handles[k].blob_cap; }
        expect(raws == 1, "a new raw snapshot replaces the previous one");
        expect(cap == (uint32_t)plat_raw_frame_size(), "raw buffer is sized to the frame");
        fake_playback = 1;
        mcp_worker_housekeeping();
        fake_playback = 0;
        raws = 0;
        for (k = 0; k < MCP_HANDLES; k++)
            if (mcp_handles[k].used && (mcp_handles[k].kind == 4 || mcp_handles[k].kind == 5)) raws++;
        expect(raws == 0, "playback releases live view and raw frame copies");
    }
    plat_video_start();
    mcp_recording_owned = 1;
    mcp_video_max_s = 1;
    mcp_video_start_ms = 0;
    mcp_video_stop_unknown = 0;
    for (i = 0; i < 1200; i++) plat_now_ms();
    mcp_worker_housekeeping();
    expect(mcp_video_stop_unknown == 0, "max duration stop keeps a clip the backend wrote");
    expect(mcp_video_pending_clip[0] == '/', "max duration stores the clip path for video_stop");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":313,\"method\":\"tools/call\",\"params\":{\"name\":\"video_status\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"state\":\"idle\"") != NULL, "status is idle after max duration stop");
    expect(strstr(json, "\"pending_clip\":\"/DCIM/VID_") != NULL, "status shows the pending clip");
    expect(strstr(json, "\"max_duration_unfinalized\":false") != NULL, "status does not claim an unfinished clip");
    {
        uint32_t before_seq = mcp_event_seq;
        int gap = 0;
        int i = mcp_event_first(before_seq - 1, &gap);
        expect(i >= 0, "max duration publishes an event");
        if (i >= 0) {
            int idx = (mcp_event_head + i) % MCP_EVENTS;
            expect(mcp_events[idx].kind == 7, "max duration uses the video event kind");
            expect(strstr(mcp_events[idx].text, "/DCIM/VID_") != NULL, "the max duration event carries the clip path");
        }
    }
    rpc("{\"jsonrpc\":\"2.0\",\"id\":310,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"vstop1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"finalized\":true") != NULL, "a max duration stop reports the clip");
    expect(strstr(json, "/DCIM/VID_") != NULL, "the max duration clip path is the saved file");
    expect(strstr(json, "stopped at max duration") != NULL, "the response names the auto-stop");
    expect(mcp_video_pending_clip[0] == 0, "video_stop clears the pending clip");
    plat_video_start();
    mcp_recording_owned = 1;
    mcp_video_max_s = 1;
    mcp_video_start_ms = 0;
    mcp_host_failpoint = 10;
    mcp_worker_housekeeping();
    expect(mcp_video_stop_unknown == 1, "max duration without a clip stays unfinished");
    expect(mcp_video_pending_clip[0] == 0, "an unfinished max duration has no pending clip");
    mcp_host_failpoint = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":312,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"vstop2\"}}}", json, sizeof(json));
    expect(strstr(json, "OUTCOME_UNKNOWN") != NULL, "max duration without a clip is not a finalized file");
    expect(mcp_video_stop_unknown == 1, "an unfinished max duration stays unfinished after video_stop");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":314,\"method\":\"tools/call\",\"params\":{\"name\":\"video_status\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"max_duration_unfinalized\":true") != NULL, "status keeps the unfinished max-duration flag");
    {
        uint8_t hello[256];
        uint32_t out_len = 0, rc = 0;
        mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
        expect(mcp_video_stop_unknown == 1, "HELLO keeps unfinished max-duration state for video_stop");
        expect(mcp_lease_finalize_only == 1, "HELLO with an unfinished clip stays finalize-only");
        plat_host_publish_clip("/DCIM/VID_LATE.MOV");
        rpc("{\"jsonrpc\":\"2.0\",\"id\":315,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"vstop4\"}}}", json, sizeof(json));
        expect(strstr(json, "\"finalized\":true") != NULL, "video_stop retries last_clip after an unfinished stop");
        expect(strstr(json, "/DCIM/VID_LATE.MOV") != NULL, "the recovered stop reports the late clip");
        expect(mcp_video_stop_unknown == 0, "a recovered clip clears the unfinished-stop flag");
        mcp_apply_deferred_expired_lock();
        expect(mcp_lease_finalize_only == 0, "finalizing the late clip ends finalize-only");
    }
    /* Canon's own movie on the card that is not Canon's */
    for (i = 0; i < 2; i++) {
        extern char plat_host_clip_drive;
        plat_host_clip_drive = i ? 'A' : 'B';
        plat_video_start();
        mcp_recording_owned = 1;
        plat_video_stop();
        rpc(i ? "{\"jsonrpc\":\"2.0\",\"id\":316,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"vstop5\"}}}"
              : "{\"jsonrpc\":\"2.0\",\"id\":316,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"vstop6\"}}}", json, sizeof(json));
        expect(strstr(json, "\"finalized\":true") && strstr(json, i ? "\"volume\":\"cf\"" : "\"volume\":\"sd\""),
               "video_stop finds the clip on either card and names the card");
        {
            char native[64];
            native[0] = plat_host_clip_drive;
            native[1] = ':';
            plat_last_clip(native + 2, (int)sizeof(native) - 2);
            plat_fs_remove(native);
        }
        plat_host_clip_drive = 'B';
    }
    {
        uint8_t hello[256];
        uint32_t out_len = 0, rc = 0;
        plat_video_start();
        mcp_recording_owned = 1;
        mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
        expect(mcp_recording_owned == 1 && plat_is_recording(), "HELLO does not stop an owned recording");
        expect(mcp_lease_finalize_only == 1, "HELLO with an owned recording stays finalize-only");
        plat_video_stop();
        mcp_recording_owned = 0;
        mcp_apply_deferred_expired_lock();
        expect(mcp_lease_finalize_only == 0, "stopping the owned recording ends finalize-only");
        /* Fresh lease for later tests; HELLO after finalize-only teardown. */
        mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
        plat_set_writes_unlocked(1);
        plat_set_profile(4);
        mcp_host_profile = -1;
        mcp_expired_lock = 0;
    }
}

static void test_lease_finalize_only(void)
{
    char json[2048];
    uint8_t hello[256];
    uint32_t out_len = 0, rc = 0;
    int tick;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
    plat_set_writes_unlocked(1);
    plat_set_profile(1);
    mcp_host_profile = 1;
    plat_video_start();
    mcp_recording_owned = 1;
    mcp_lease_last_ms = plat_now_ms() - 70000;
    mcp_expire_lease();
    expect(mcp_lease_finalize_only == 1, "idle expiry with recording enters finalize-only");
    expect(mcp_lease_active == 1, "finalize-only keeps the lease for video_stop");
    expect(mcp_expired_lock == 0, "write lock is not latched while recording");
    expect(mcp_recording_owned == 1 && plat_is_recording(), "owned recording keeps running");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":582,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/\"}}}", json, sizeof(json));
    expect(strstr(json, "NOT_AVAILABLE_IN_STATE") != NULL, "finalize-only rejects unrelated tools");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":584,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_state\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"ok\":true") != NULL && strstr(json, "\"isError\":true") == NULL, "finalize-only still allows camera_state");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":583,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"vfstop\"}}}", json, sizeof(json));
    expect(strstr(json, "\"finalized\"") != NULL || strstr(json, "OUTCOME_UNKNOWN") != NULL, "video_stop still runs in finalize-only");
    expect(mcp_lease_finalize_only == 0 || mcp_video_stop_unknown == 1, "finalize-only clears after stop unless outcome unknown");
    if (mcp_video_stop_unknown) {
        mcp_video_stop_unknown = 0;
        mcp_apply_deferred_expired_lock();
    }
    expect(mcp_expired_lock == 1 || plat_is_fake(), "deferred lock latches after recording clears");
    mcp_expired_lock = 0;
    mcp_lease_finalize_only = 0;
    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    mcp_host_profile = -1;
}

/* On the camera the worker runs the call before the host's FETCH arrives, and
 * keeps running housekeeping in between. A call that ends the lease must still
 * hand its reply over FETCH and ACK. */
static void test_lease_end_reply(void)
{
    static const char stop[] = "{\"jsonrpc\":\"2.0\",\"id\":590,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"vfwire\"}}}";
    static uint8_t out[MCP_FRAME_HEADER + MCP_JSON_MAX + 1];
    uint32_t out_len = 0, rc = 0;
    uint32_t n = (uint32_t)strlen(stop);
    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc);
    plat_set_writes_unlocked(1);
    plat_set_profile(1);
    plat_video_start();
    mcp_recording_owned = 1;
    mcp_lease_last_ms = plat_now_ms() - 70000;
    mcp_expire_lease();
    expect(mcp_lease_finalize_only == 1 && mcp_lease_active, "idle expiry while recording keeps a finalize-only lease");
    expect(mcp_wire(MCP_SUB_SUBMIT, 40, n, 0, 0, (const uint8_t *)stop, n, out, sizeof(out), &out_len, &rc) == 0,
           "video_stop is accepted in finalize-only");
    {
        static const char state[] = "{\"jsonrpc\":\"2.0\",\"id\":591,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_state\",\"arguments\":{}}}";
        uint32_t sn = (uint32_t)strlen(state);
        expect(mcp_wire(MCP_SUB_SUBMIT, 41, sn, 0, 0, (const uint8_t *)state, sn, out, sizeof(out), &out_len, &rc) == 0,
               "a second request is queued behind video_stop");
    }
    mcp_worker_poll();
    mcp_worker_poll();
    expect(!mcp_lease_active && mcp_slots != NULL, "the ended lease keeps the unread reply");
    expect(mcp_wire(MCP_SUB_FETCH, 41, 0, MCP_JSON_MAX, 0, NULL, 0, out, sizeof(out), &out_len, &rc) == 0 &&
           out[8] == MCP_ST_PENDING, "a request queued behind the lease end reads as pending, not as an error");
    expect(mcp_wire(MCP_SUB_ACK, 41, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc) < 0,
           "a pending request cannot be acknowledged");
    rc = 0;
    expect(mcp_wire(MCP_SUB_FETCH, 40, 0, MCP_JSON_MAX, 0, NULL, 0, out, sizeof(out), &out_len, &rc) == 0 &&
           rc == PTP_RC_OK && out_len > MCP_FRAME_HEADER, "the reply of the call that ended the lease can be fetched");
    out[out_len < sizeof(out) ? out_len : sizeof(out) - 1] = 0;
    expect(out[8] == MCP_ST_COMPLETE && strstr((const char *)out + MCP_FRAME_HEADER, "\"finalized\":true") != NULL,
           "the fetched reply reports the finalized clip");
    expect(mcp_wire(MCP_SUB_FETCH, 39, 0, MCP_JSON_MAX, 0, NULL, 0, out, sizeof(out), &out_len, &rc) < 0 &&
           rc == PTP_RC_ERROR, "unknown requests stay closed after the lease ended");
    expect(mcp_wire(MCP_SUB_SUBMIT, 42, n, 0, 0, (const uint8_t *)stop, n, out, sizeof(out), &out_len, &rc) < 0,
           "no new request is accepted after the lease ended");
    expect(mcp_wire(MCP_SUB_ACK, 40, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc) == 0 && rc == PTP_RC_OK,
           "the last reply can be acknowledged");
    mcp_worker_housekeeping();
    expect(mcp_slots == NULL, "the slots are freed once the last reply is acknowledged");
    expect(mcp_wire(MCP_SUB_FETCH, 40, 0, MCP_JSON_MAX, 0, NULL, 0, out, sizeof(out), &out_len, &rc) < 0,
           "an acknowledged reply is gone");
    expect(mcp_wire(MCP_SUB_FETCH, 41, 0, MCP_JSON_MAX, 0, NULL, 0, out, sizeof(out), &out_len, &rc) < 0 &&
           rc == PTP_RC_ERROR, "the request that could not run ends as an error");

    /* A host that never acknowledges does not pin the slots past the idle timeout. */
    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc);
    plat_video_start();
    mcp_recording_owned = 1;
    mcp_lease_last_ms = plat_now_ms() - 70000;
    mcp_expire_lease();
    mcp_wire(MCP_SUB_SUBMIT, 43, n, 0, 0, (const uint8_t *)stop, n, out, sizeof(out), &out_len, &rc);
    mcp_worker_poll();
    mcp_worker_housekeeping();
    expect(mcp_slots != NULL, "an unread reply survives housekeeping");
    mcp_lease_last_ms = plat_now_ms() - 70000;
    mcp_worker_housekeeping();
    expect(mcp_slots == NULL, "an unread reply is dropped once the host is idle");

    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc);
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    mcp_host_profile = -1;
    mcp_expired_lock = 0;
}

static void test_lease_release_policy(void)
{
    char json[2048];
    char grant[96];
    char req[640];
    char args[96];
    uint8_t hello[2048];
    uint32_t out_len = 0, rc = 0;
    int tick;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
    plat_set_writes_unlocked(0);
    plat_set_profile(0);
    mcp_host_profile = 0;
    snprintf(args, sizeof(args), "{\"lease_id\":\"%s\"}", mcp_lease_id);
    snprintf(req, sizeof(req),
             "{\"jsonrpc\":\"2.0\",\"id\":580,\"method\":\"tools/call\",\"params\":{\"name\":\"device_lease_release\",\"arguments\":%s}}",
             args);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "PERMISSION_DENIED") != NULL, "read-only cannot release the lease");
    expect(mcp_lease_active == 1, "denied lease release leaves the lease active");
    plat_set_writes_unlocked(1);
    plat_set_profile(1);
    mcp_host_profile = 1;
    make_grant("lease1", "device_lease_release", args, grant);
    snprintf(req, sizeof(req),
             "{\"jsonrpc\":\"2.0\",\"id\":581,\"method\":\"tools/call\",\"params\":{\"name\":\"device_lease_release\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"lease1\",\"profile\":1,\"grant\":\"%s\"}}}",
             args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"released\":true") != NULL, "write profile can release the lease");
    expect(mcp_lease_active == 0, "a successful release clears the lease");
    /* Re-open a lease so later tests still have an active session. */
    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
    expect(mcp_lease_active == 1, "HELLO after release starts a new lease");
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    mcp_host_profile = -1;
}

static void test_sensor_watch(void)
{
    char json[2048];
    int tick;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":559,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_read\",\"arguments\":{\"ids\":[\"battery_bars_but_this_name_is_far_too_long\"]}}}", json, sizeof(json));
    expect((strstr(json, "sensor id is too long") != NULL || strstr(json, "string exceeds maxLength") != NULL) && strstr(json, "\"value\"") == NULL, "a long sensor id is not truncated into a sample");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":560,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_watch_open\",\"arguments\":{\"ids\":[\"battery_bars\"],\"interval_ms\":100,\"duration_s\":3601},\"_mcp\":{\"op_id\":\"wat1\"}}}", json, sizeof(json));
    expect(strstr(json, "3600") != NULL, "a long sensor watch is rejected");
    expect(mcp_watch_active == 0, "a rejected watch is not armed");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":561,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_watch_open\",\"arguments\":{\"ids\":[\"a\",\"b\",\"c\",\"d\",\"e\",\"f\",\"g\",\"h\",\"i\"],\"interval_ms\":100},\"_mcp\":{\"op_id\":\"wat2\"}}}", json, sizeof(json));
    expect(strstr(json, "at most 8") != NULL, "a ninth sensor is rejected");
    expect(mcp_watch_active == 0, "an oversized watch is not armed");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":562,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_watch_open\",\"arguments\":{\"ids\":[\"battery_bars\",\"heap_free\"],\"interval_ms\":50,\"duration_s\":2},\"_mcp\":{\"op_id\":\"wat3\"}}}", json, sizeof(json));
    expect(strstr(json, "\"interval_ms\":100") != NULL && strstr(json, "\"duration_s\":2") != NULL && strstr(json, "\"sensors\":2") != NULL, "a watch reports the applied interval and duration");
    expect(mcp_watch_active == 1, "a valid watch is armed");
    {
        char req[320];
        for (tick = 0; tick < 2001; tick++) plat_now_ms();
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":564,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_watch_poll\",\"arguments\":{\"watch_id\":\"%s\"}}}", mcp_watch_id);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "elapsed") != NULL, "a watch stops when its duration elapses");
        expect(mcp_watch_active == 0, "an elapsed watch is disarmed");
    }
}

static void hmac_bytes(const uint8_t *data, uint32_t len, uint8_t out[32])
{
    const uint8_t *key = mcp_session_key();
    uint8_t k[64], ipad[64], opad[64], inner[32], outer[96];
    sha256_ctx ctx;
    uint32_t i;
    memset(k, 0, sizeof(k));
    if (key) memcpy(k, key, 32);
    for (i = 0; i < 64; i++) {
        ipad[i] = (uint8_t)(k[i] ^ 0x36);
        opad[i] = (uint8_t)(k[i] ^ 0x5c);
    }
    sha256_init(&ctx);
    sha256_update(&ctx, ipad, 64);
    if (data && len) sha256_update(&ctx, data, len);
    sha256_final(&ctx, inner);
    memcpy(outer, opad, 64);
    memcpy(outer + 64, inner, 32);
    sha256(outer, 96, out);
}

static uint64_t pkg_ms = 1700000000000ull;

/* Builds what tools/camera_mcp/package.py writes. */
static int build_package(uint8_t *out, int cap, const char *kind, int count, const char *const *paths,
                         const char *const *bodies, const char *from_build, const char *boot)
{
    char man[1024], list[512] = "", hex[65];
    uint32_t man_len, plen = 0, n;
    int i, at = 0;
    for (i = 0; i < count; i++) {
        uint32_t len = (uint32_t)strlen(bodies[i]);
        sha256_hex((const uint8_t *)bodies[i], len, hex);
        at += snprintf(list + at, sizeof(list) - (size_t)at, "%s{\"path\":\"%s\",\"size\":\"%u\",\"sha256\":\"%s\"}",
                       i ? "," : "", paths[i], len, hex);
        plen += len;
    }
    man_len = (uint32_t)snprintf(man, sizeof(man),
                       "{\"schema_version\":1,\"kind\":\"%s\",\"platform\":\"5D4.133\",\"canon_firmware\":\"1.3.3\","
                       "\"from_build_ids\":[\"%s\"],\"to_build_id\":\"host-sim\",\"module_abi\":\"module-8\","
                       "\"config_schema_version\":1,\"boot_id\":\"%s\",\"created_ms\":\"%llu\",\"total_bytes\":\"%u\","
                       "\"files\":[%s],\"signature\":{\"algorithm\":\"HMAC-SHA256\",\"key_id\":\"grant\"}}",
                       kind, from_build, boot, (unsigned long long)++pkg_ms, plen, list);
    if (man_len >= sizeof(man) || 6 + 4 + man_len + 4 + plen + 32 > (uint32_t)cap) return -1;
    memcpy(out, "MLPK1\n", 6);
    memcpy(out + 6, &man_len, 4);
    memcpy(out + 10, man, man_len);
    n = 10 + man_len;
    memcpy(out + n, &plen, 4);
    n += 4;
    for (i = 0; i < count; i++) {
        memcpy(out + n, bodies[i], strlen(bodies[i]));
        n += (uint32_t)strlen(bodies[i]);
    }
    hmac_bytes(out, n, out + n);
    return (int)n + 32;
}

static int build_module_package(uint8_t *out, int cap, const char *from_build, const uint8_t *payload, uint32_t plen, int bad_mac)
{
    const char *path = "ML/MODULES/LUA.MO", *body;
    char text[8] = {0};
    int n;
    memcpy(text, payload, plen);
    body = text;
    n = build_package(out, cap, "module", 1, &path, &body, from_build, mcp_boot_id);
    if (n > 0 && bad_mac) out[n - 32] ^= 0xff;
    return n;
}

static int stage_update_bytes(const uint8_t *pkg, uint32_t n)
{
    int i;
    for (i = 0; i < MCP_HANDLES; i++) {
        if (mcp_handles[i].used && strcmp(mcp_handles[i].mode, "update") == 0) {
            if (!mcp_handles[i].stage_path[0]) return -1;
            if (plat_fs_write_all(mcp_handles[i].stage_path, pkg, n) < 0) return -1;
            mcp_handles[i].received = n;
            mcp_update_bytes = n;
            return 0;
        }
    }
    return -1;
}

static void copy_json_str(const char *json, const char *key, char *dst, int cap)
{
    const char *p = strstr(json, key);
    int i = 0;
    dst[0] = 0;
    if (!p) return;
    p += strlen(key);
    while (p[i] && p[i] != '"' && i + 1 < cap) {
        dst[i] = p[i];
        i++;
    }
    dst[i] = 0;
}

static void test_update_digest(void)
{
    char json[2048];
    char grant[96];
    char req[700];
    char id[80];
    char digest[65];
    const char *big_args = "{\"kind\":\"module\",\"manifest\":{\"total_bytes\":\"999999999999\"}}";
    const char *empty_man = "{\"kind\":\"module\",\"manifest\":{}}";
    const char *junk_man = "{\"kind\":\"module\",\"manifest\":{\"total_bytes\":\"4abc\"}}";
    const char *p;
    uint8_t pkg[2048];
    uint8_t oldmod[4] = {'O', 'L', 'D', '!'};
    uint8_t newmod[4] = {'N', 'E', 'W', '!'};
    uint8_t back[4];
    uint32_t got = 0;
    int n, tick;
    char begin_args[80];
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    plat_set_profile(4);
    plat_set_writes_unlocked(1);
    plat_lv_disable();
    make_grant("upd0a", "ml_update_begin", empty_man, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":568,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"upd0a\",\"grant\":\"%s\"}}}", empty_man, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "total_bytes") != NULL, "update begin requires manifest.total_bytes");
    make_grant("upd0b", "ml_update_begin", junk_man, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":569,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"upd0b\",\"grant\":\"%s\"}}}", junk_man, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "all digits") != NULL || strstr(json, "INVALID_ARGUMENT") != NULL, "update begin rejects a non-digit total_bytes");
    {
        const char *spoof = "{\"kind\":\"module\",\"manifest\":{\"label\":\"total_bytes64\",\"total_bytes\":\"4\"}}";
        make_grant("upd0c", "ml_update_begin", spoof, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":567,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"upd0c\",\"grant\":\"%s\"}}}", spoof, grant);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "unknown manifest field") != NULL, "update begin rejects non-total_bytes manifest keys");
    }
    rpc("{\"jsonrpc\":\"2.0\",\"id\":566,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"best_effort\",\"changes\":[{\"a\":\"key\",\"b\":\"iso\",\"value\":\"3200\"}]},\"_mcp\":{\"op_id\":\"batchspoof\"}}}", json, sizeof(json));
    expect(strstr(json, "unknown batch change field") != NULL, "batch rejects decoy keys that are not key/value");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":565,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\",\"iso\"]}}}", json, sizeof(json));
    expect(strstr(json, "array exceeds maxItems") != NULL, "string key arrays still enforce maxItems");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":564,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"iso{\",\"aperture\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"iso{\"") != NULL || strstr(json, "iso") != NULL, "braces inside string keys do not break array scans");
    make_grant("upd0", "ml_update_begin", big_args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":570,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"upd0\",\"grant\":\"%s\"}}}", big_args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "OUT_OF_RANGE") != NULL, "an overflowing update size is rejected");

    n = build_module_package(pkg, (int)sizeof(pkg), "other-build", newmod, 4, 0);
    expect(n > 0, "mismatch package builds");
    snprintf(begin_args, sizeof(begin_args), "{\"kind\":\"module\",\"manifest\":{\"total_bytes\":\"%d\"}}", n);
    make_grant("upd1", "ml_update_begin", begin_args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":571,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"upd1\",\"grant\":\"%s\"}}}", begin_args, grant);
    rpc(req, json, sizeof(json));
    copy_json_str(json, "\"update_id\":\"", id, (int)sizeof(id));
    expect(id[0] != 0, "update begin returns an id");
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\"}", id);
    make_grant("upd2", "ml_update_verify", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":572,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_verify\",\"arguments\":{\"update_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd2\",\"grant\":\"%s\"}}}", id, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "has not been received") != NULL, "verify refuses an empty update");
    expect(strcmp(mcp_update_state, "VERIFIED") != 0, "an empty update is not verified");
    expect(stage_update_bytes(pkg, (uint32_t)n) == 0, "mismatch package stages on the card");
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\"}", id);
    make_grant("upd3", "ml_update_verify", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":573,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_verify\",\"arguments\":{\"update_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd3\",\"grant\":\"%s\"}}}", id, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "running build") != NULL, "verify rejects a from_build_ids mismatch");
    expect(strcmp(mcp_update_state, "VERIFIED") != 0, "a mismatched package is not verified");

    n = build_module_package(pkg, (int)sizeof(pkg), "host-sim", newmod, 4, 1);
    expect(n > 0, "bad-mac package builds");
    snprintf(begin_args, sizeof(begin_args), "{\"kind\":\"module\",\"manifest\":{\"total_bytes\":\"%d\"}}", n);
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    make_grant("upd3b", "ml_update_begin", begin_args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":580,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"upd3b\",\"grant\":\"%s\"}}}", begin_args, grant);
    rpc(req, json, sizeof(json));
    copy_json_str(json, "\"update_id\":\"", id, (int)sizeof(id));
    expect(stage_update_bytes(pkg, (uint32_t)n) == 0, "bad-mac package stages");
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\"}", id);
    make_grant("upd3c", "ml_update_verify", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":581,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_verify\",\"arguments\":{\"update_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd3c\",\"grant\":\"%s\"}}}", id, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "signature mismatch") != NULL, "verify rejects a bad package signature");

    plat_fs_mkdir("B:/ML");
    plat_fs_mkdir("B:/ML/MODULES");
    plat_fs_write_all("B:/ML/MODULES/LUA.MO", oldmod, 4);
    n = build_module_package(pkg, (int)sizeof(pkg), "host-sim", newmod, 4, 0);
    expect(n > 0, "compatible package builds");
    snprintf(begin_args, sizeof(begin_args), "{\"kind\":\"module\",\"manifest\":{\"total_bytes\":\"%d\"}}", n);
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    make_grant("upd4", "ml_update_begin", begin_args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":582,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"upd4\",\"grant\":\"%s\"}}}", begin_args, grant);
    rpc(req, json, sizeof(json));
    copy_json_str(json, "\"update_id\":\"", id, (int)sizeof(id));
    expect(stage_update_bytes(pkg, (uint32_t)n) == 0, "compatible package stages");
    {
        int i;
        for (i = 0; i < MCP_HANDLES; i++) {
            if (mcp_handles[i].used && strcmp(mcp_handles[i].mode, "update") == 0)
                mcp_handles[i].received = (uint32_t)(n - 1);
        }
    }
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\"}", id);
    make_grant("upd5", "ml_update_verify", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":583,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_verify\",\"arguments\":{\"update_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd5\",\"grant\":\"%s\"}}}", id, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "incomplete") != NULL, "verify rejects a short payload");
    expect(stage_update_bytes(pkg, (uint32_t)n) == 0, "complete package is restaged");
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\"}", id);
    make_grant("upd6", "ml_update_verify", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":584,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_verify\",\"arguments\":{\"update_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd6\",\"grant\":\"%s\"}}}", id, grant);
    rpc(req, json, sizeof(json));
    copy_json_str(json, "\"plan_digest\":\"", digest, (int)sizeof(digest));
    expect(digest[0] != 0 && strcmp(mcp_update_state, "VERIFIED") == 0, "a signed compatible package verifies");
    expect(strstr(json, "HMAC-SHA256") != NULL, "verify names the grant-key signature");
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\",\"plan_digest\":\"%s\"}", id, digest);
    make_grant("upd7", "ml_update_commit", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":585,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_commit\",\"arguments\":{\"update_id\":\"%s\",\"plan_digest\":\"%s\"},\"_mcp\":{\"op_id\":\"upd7\",\"grant\":\"%s\"}}}", id, digest, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "INSTALLED_PENDING_BOOT") != NULL, "commit installs and waits for restart");
    expect(plat_fs_read("B:/ML/MODULES/LUA.MO", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, newmod, 4) == 0,
           "commit writes the new module bytes");
    expect(plat_fs_exists("B:/ML/MODULES/LUA.BAK"), "commit keeps a backup of the previous module");
    {
        char model[8], serial[16], fw[16], mlver[16], build[48], boot[16];
        plat_identity(model, (int)sizeof(model), serial, (int)sizeof(serial), fw, (int)sizeof(fw),
                      mlver, (int)sizeof(mlver), build, (int)sizeof(build), boot, (int)sizeof(boot));
        snprintf(req, sizeof(req), "{\"update_id\":\"%s\",\"expected_build_id\":\"%s\"}", id, build);
        make_grant("upd9a", "ml_update_confirm_boot", req, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":588,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_confirm_boot\",\"arguments\":{\"update_id\":\"%s\",\"expected_build_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd9a\",\"grant\":\"%s\"}}}", id, build, grant);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "requires a restart") != NULL, "boot confirmation refuses the commit boot");
        expect(strcmp(mcp_update_state, "INSTALLED_PENDING_BOOT") == 0, "a refused confirmation leaves the update pending");
        strncpy(mcp_boot_id, "boot-sim-2", sizeof(mcp_boot_id) - 1);
        mcp_boot_id[sizeof(mcp_boot_id) - 1] = 0;
        snprintf(req, sizeof(req), "{\"update_id\":\"%s\",\"expected_build_id\":\"%s\"}", id, build);
        make_grant("upd9b", "ml_update_confirm_boot", req, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":589,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_confirm_boot\",\"arguments\":{\"update_id\":\"%s\",\"expected_build_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd9b\",\"grant\":\"%s\"}}}", id, build, grant);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "\"confirmed\":true") != NULL, "boot confirmation succeeds after the boot id changes");
        strncpy(mcp_boot_id, "boot-sim-1", sizeof(mcp_boot_id) - 1);
        mcp_boot_id[sizeof(mcp_boot_id) - 1] = 0;
    }
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\",\"dry_run\":false}", id);
    make_grant("upd8", "ml_update_rollback", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":586,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_rollback\",\"arguments\":{\"update_id\":\"%s\",\"dry_run\":false},\"_mcp\":{\"op_id\":\"upd8\",\"grant\":\"%s\"}}}", id, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"applied\":true") != NULL, "rollback restores the previous module");
    expect(plat_fs_read("B:/ML/MODULES/LUA.MO", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, oldmod, 4) == 0,
           "rollback puts the previous module bytes back");
    {
        char model[8], serial[16], fw[16], mlver[16], build[48], boot[16];
        plat_identity(model, (int)sizeof(model), serial, (int)sizeof(serial), fw, (int)sizeof(fw),
                      mlver, (int)sizeof(mlver), build, (int)sizeof(build), boot, (int)sizeof(boot));
        snprintf(req, sizeof(req), "{\"update_id\":\"%s\",\"expected_build_id\":\"%s\"}", id, build);
        make_grant("upd9", "ml_update_confirm_boot", req, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":587,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_confirm_boot\",\"arguments\":{\"update_id\":\"%s\",\"expected_build_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd9\",\"grant\":\"%s\"}}}", id, build, grant);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "no pending boot") != NULL, "boot confirmation requires an installed update");
        expect(strcmp(mcp_update_state, "BOOT_CONFIRMED") != 0, "boot confirmation does not invent a new boot");
    }
    /* Later fake-FS tests need these slots back. */
    plat_fs_remove("B:/ML/MODULES/LUA.MO");
    plat_fs_remove("B:/ML/MODULES/LUA.BAK");
    plat_fs_remove("B:/MCPUPD/STATE");
    plat_fs_remove("B:/MCPUPD/STATE2");
    plat_fs_remove("B:/MCPUPD");
    plat_fs_remove("B:/ML/MODULES");
    plat_fs_remove("B:/ML");
    mcp_update_used = 0;
    (void)p;
}

/* A connection must not read the card: the PTP task has 4 KB of stack. The worker reads the
 * journal before it takes the first request, so no tool sees the time in between. */
static void test_hello_leaves_journal_to_worker(void)
{
    static const struct { const char *text, *state; } cases[] = {
        {"MCPUPD1\nROLLED_BACK\nupd-9\nhost-sim\ncore\nboot-sim-1\n1\nAUTOEXEC.BIN|0|B:/AUTOEXEC.BAK|-\n", "ROLLED_BACK"},
        {"MCPUPD1\nCOMMITTING\nupd-9\nhost-sim\ncore\nboot-sim-1\n1\nAUTOEXEC.BIN|0|B:/AUTOEXEC.BAK|-\n", "COMMITTING"},
        {"MCPUPD1\nROLLED_B", "RECOVERY_REQUIRED"},
        {"", "RECOVERY_REQUIRED"},
        {NULL, "idle"},
    };
    const char *info = "{\"jsonrpc\":\"2.0\",\"id\":77,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_core_info\",\"arguments\":{}}}";
    uint8_t out[2048];
    char want[48];
    uint32_t n, rc;
    unsigned i;
    int twice;
    plat_fs_mkdir("B:/MCPUPD");
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const char *t = cases[i].text;
        if (t) {
            plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)t, (uint32_t)strlen(t));
            plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)t, (uint32_t)strlen(t));
        } else {
            plat_fs_remove("B:/MCPUPD/STATE");
            plat_fs_remove("B:/MCPUPD/STATE2");
        }
        snprintf(want, sizeof(want), "\"update_status\":\"%s\"", cases[i].state);
        for (twice = 0; twice < 2; twice++) {
            expect(mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, out, sizeof(out), &n, &rc) == 0, "connect with a journal on the card");
            expect(mcp_update_stale == 1 && mcp_update_used == 0, "the connection itself does not read the journal");
            expect(mcp_wire(MCP_SUB_SUBMIT, 1, (uint32_t)strlen(info), 0, 0, (const uint8_t *)info, (uint32_t)strlen(info),
                            out, sizeof(out), &n, &rc) == 0, "a request may arrive before the worker ran");
            mcp_worker_poll();
            expect(mcp_wire(MCP_SUB_FETCH, 1, 0, 0, 0, NULL, 0, out, sizeof(out) - 1, &n, &rc) == 0, "its reply is there");
            out[n] = 0;
            { uint32_t k; for (k = 0; k < n; k++) if (!out[k]) out[k] = ' '; }   /* binary header before the text */
            expect(strstr((char *)out, want) != NULL, want);
            expect(mcp_update_stale == 0, "the worker read the journal once");
        }
    }
    plat_fs_remove("B:/MCPUPD");
    mcp_update_used = 0;
    mcp_update_state[0] = 0;
}

static void test_update_journal_recovery(void)
{
    const char *prepared =
        "MCPUPD1\nPREPARED\nupd-9\nhost-sim\nmodule\nboot-sim-1\n1\nML/MODULES/LUA.MO|1|B:/ML/MODULES/LUA.BAK|-\n";
    const char *bad =
        "MCPUPD1\nCOMMITTING\nupd-9\nhost-sim\nmodule\nboot-sim-1\n1\nDCIM/EVIL.JPG|0|B:/ML/MODULES/LUA.BAK|-\n";
    uint8_t oldmod[4] = {'O', 'L', 'D', '!'};
    uint8_t newmod[4] = {'N', 'E', 'W', '!'};
    uint8_t back[4];
    uint32_t got = 0;
    char oldhex[65];
    char recovery[192];
    sha256_hex(oldmod, 4, oldhex);
    plat_fs_mkdir("B:/ML");
    plat_fs_mkdir("B:/ML/MODULES");
    plat_fs_mkdir("B:/MCPUPD");
    plat_fs_mkdir("B:/DCIM");
    expect(plat_fs_write_all("B:/ML/MODULES/LUA.MO", oldmod, 4) == 0, "journal test plants the current module");
    expect(plat_fs_write_all("B:/DCIM/EVIL.JPG", oldmod, 4) == 0, "journal test plants an unrelated file");
    expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)prepared, (uint32_t)strlen(prepared)) == 0 &&
           plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)prepared, (uint32_t)strlen(prepared)) == 0,
           "prepared journal is stored");
    mcp_update_used = 0;
    mcp_update_boot();
    expect(strcmp(mcp_update_state, "ROLLED_BACK") == 0, "a prepared journal is cleared without restore");
    expect(plat_fs_read("B:/ML/MODULES/LUA.MO", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, oldmod, 4) == 0,
           "prepared recovery leaves the current module");
    expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)bad, (uint32_t)strlen(bad)) == 0 &&
           plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)bad, (uint32_t)strlen(bad)) == 0,
           "bad journal is stored");
    mcp_update_used = 0;
    mcp_update_state[0] = 0;
    mcp_update_boot();
    expect(mcp_update_used == 1 && strcmp(mcp_update_state, "RECOVERY_REQUIRED") == 0,
           "a journal path outside the install allowlist stays in recovery");
    expect(plat_fs_read("B:/DCIM/EVIL.JPG", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, oldmod, 4) == 0,
           "a rejected journal does not delete an unrelated file");
    expect(plat_fs_write_all("B:/ML/MODULES/LUA.MO", newmod, 4) == 0 &&
           plat_fs_write_all("B:/ML/MODULES/LUA.BAK", oldmod, 4) == 0, "recovery test plants the new module and its backup");
    snprintf(recovery, sizeof(recovery),
             "MCPUPD1\nRECOVERY_REQUIRED\nupd-9\nhost-sim\nmodule\nboot-sim-1\n1\nML/MODULES/LUA.MO|1|B:/ML/MODULES/LUA.BAK|%s\n",
             oldhex);
    expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)recovery, (uint32_t)strlen(recovery)) == 0 &&
           plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)recovery, (uint32_t)strlen(recovery)) == 0,
           "recovery journal is stored");
    mcp_update_used = 0;
    mcp_update_boot();
    expect(strcmp(mcp_update_state, "ROLLED_BACK") == 0, "recovery required is retried on the next start");
    expect(plat_fs_read("B:/ML/MODULES/LUA.MO", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, oldmod, 4) == 0,
           "a matching backup restores the previous module");
    expect(plat_fs_write_all("B:/ML/MODULES/LUA.MO", newmod, 4) == 0 &&
           plat_fs_write_all("B:/ML/MODULES/LUA.BAK", newmod, 2) == 0, "a short backup is planted");
    expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)recovery, (uint32_t)strlen(recovery)) == 0 &&
           plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)recovery, (uint32_t)strlen(recovery)) == 0,
           "recovery journal is stored again");
    mcp_update_used = 0;
    mcp_update_boot();
    expect(strcmp(mcp_update_state, "RECOVERY_REQUIRED") == 0, "a backup that fails its hash stays in recovery");
    expect(plat_fs_read("B:/ML/MODULES/LUA.MO", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, newmod, 4) == 0,
           "a bad backup does not replace the live module");
    {
        const char *empty_prepared =
            "MCPUPD1\nPREPARED\nupd-9\nhost-sim\nmodule\nboot-sim-1\n1\nML/MODULES/LUA.MO|1|B:/ML/MODULES/LUA.BAK|\n";
        char partial[256];
        expect(plat_fs_write_all("B:/ML/MODULES/LUA.MO", oldmod, 4) == 0, "empty-hash test restores the old module");
        expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)empty_prepared, (uint32_t)strlen(empty_prepared)) == 0 &&
               plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)empty_prepared, (uint32_t)strlen(empty_prepared)) == 0,
               "production prepared journal with an empty hash is stored");
        mcp_update_used = 0;
        mcp_update_boot();
        expect(strcmp(mcp_update_state, "ROLLED_BACK") == 0, "an empty pre-image hash still loads a prepared journal");
        expect(plat_fs_write_all("B:/ML/MODULES/LUA.MO", newmod, 4) == 0 &&
               plat_fs_write_all("B:/ML/MODULES/RAW.MO", oldmod, 4) == 0 &&
               plat_fs_write_all("B:/ML/MODULES/LUA.BAK", oldmod, 4) == 0,
               "partial commit plants the replaced module and the untouched module");
        snprintf(partial, sizeof(partial),
                 "MCPUPD1\nCOMMITTING\nupd-9\nhost-sim\nmodule\nboot-sim-1\n2\n"
                 "ML/MODULES/LUA.MO|1|B:/ML/MODULES/LUA.BAK|%s\n"
                 "ML/MODULES/RAW.MO|1|B:/MCPUPD/B1|\n",
                 oldhex);
        expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)partial, (uint32_t)strlen(partial)) == 0 &&
               plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)partial, (uint32_t)strlen(partial)) == 0,
               "partial commit journal is stored");
        mcp_update_used = 0;
        mcp_update_boot();
        expect(strcmp(mcp_update_state, "ROLLED_BACK") == 0, "a partial commit journal still recovers");
        expect(plat_fs_read("B:/ML/MODULES/LUA.MO", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, oldmod, 4) == 0,
               "the replaced module is restored from its matching backup");
        expect(plat_fs_read("B:/ML/MODULES/RAW.MO", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, oldmod, 4) == 0,
               "a file with no pre-image hash yet is left in place");
        plat_fs_remove("B:/ML/MODULES/RAW.MO");
        expect(plat_fs_write_all("B:/ML/MODULES/LUA.MO", oldmod, 4) == 0, "missing-backup test keeps the original module");
        if (plat_fs_exists("B:/ML/MODULES/LUA.BAK")) plat_fs_remove("B:/ML/MODULES/LUA.BAK");
        expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)recovery, (uint32_t)strlen(recovery)) == 0 &&
               plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)recovery, (uint32_t)strlen(recovery)) == 0,
               "recovery journal is stored without a backup");
        mcp_update_used = 0;
        mcp_update_boot();
        expect(strcmp(mcp_update_state, "ROLLED_BACK") == 0, "recovery finishes when the live file already matches the pre-image");
        expect(plat_fs_read("B:/ML/MODULES/LUA.MO", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, oldmod, 4) == 0,
               "a missing backup does not disturb a live file that already matches");
        {
            const char *legacy =
                "MCPUPD1\nCOMMITTING\nupd-9\nhost-sim\nmodule\n1\nML/MODULES/LUA.MO|1|B:/ML/MODULES/LUA.BAK\n";
            expect(plat_fs_write_all("B:/ML/MODULES/LUA.MO", newmod, 4) == 0 &&
                   plat_fs_write_all("B:/ML/MODULES/LUA.BAK", oldmod, 4) == 0,
                   "legacy journal test plants a replaced module and its backup");
            expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)legacy, (uint32_t)strlen(legacy)) == 0 &&
                   plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)legacy, (uint32_t)strlen(legacy)) == 0,
                   "previous journal format is stored");
            mcp_update_used = 0;
            mcp_update_boot();
            expect(mcp_update_used == 1 && strcmp(mcp_update_state, "RECOVERY_REQUIRED") == 0,
                   "a previous journal without a pre-image hash stays in recovery");
            expect(plat_fs_read("B:/ML/MODULES/LUA.MO", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, newmod, 4) == 0,
                   "a previous journal does not restore an unverified backup");
            mcp_update_used = 0;
            mcp_update_boot();
            expect(strcmp(mcp_update_state, "RECOVERY_REQUIRED") == 0,
                   "rewriting that journal does not treat the missing hash as untouched");
        }
        {
            const char *missing =
                "MCPUPD1\nCOMMITTING\nupd-9\nhost-sim\nmodule\nboot-sim-1\n1\nML/MODULES/LUA.MO|1|B:/ML/MODULES/LUA.BAK|-\n";
            expect(plat_fs_write_all("B:/ML/MODULES/LUA.MO", newmod, 4) == 0 &&
                   plat_fs_write_all("B:/ML/MODULES/LUA.BAK", oldmod, 4) == 0,
                   "missing-hash test plants a replaced module and its backup");
            expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)missing, (uint32_t)strlen(missing)) == 0 &&
                   plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)missing, (uint32_t)strlen(missing)) == 0,
                   "committing journal with a missing hash is stored");
            mcp_update_used = 0;
            mcp_update_boot();
            expect(strcmp(mcp_update_state, "RECOVERY_REQUIRED") == 0,
                   "a missing hash does not skip a live file that no longer matches its backup");
            expect(plat_fs_read("B:/ML/MODULES/LUA.MO", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, newmod, 4) == 0,
                   "a missing hash does not restore an unverified backup");
            plat_fs_remove("B:/ML/MODULES/LUA.MO");
            expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)missing, (uint32_t)strlen(missing)) == 0 &&
                   plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)missing, (uint32_t)strlen(missing)) == 0,
                   "missing-hash journal is stored with the live file gone");
            mcp_update_used = 0;
            mcp_update_boot();
            expect(strcmp(mcp_update_state, "RECOVERY_REQUIRED") == 0 && !plat_fs_exists("B:/ML/MODULES/LUA.MO"),
                   "a missing hash does not report rollback when the live file is gone");
            expect(plat_fs_write_all("B:/ML/MODULES/LUA.MO", oldmod, 4) == 0, "matching live file is restored for the next case");
            expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)missing, (uint32_t)strlen(missing)) == 0 &&
                   plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)missing, (uint32_t)strlen(missing)) == 0,
                   "missing-hash journal is stored with a matching live file");
            mcp_update_used = 0;
            mcp_update_boot();
            expect(strcmp(mcp_update_state, "ROLLED_BACK") == 0, "a missing hash finishes when the live file still matches its backup");
            expect(plat_fs_write_all("B:/MCPUPD/STATE", (const uint8_t *)"MCPUPD1\n", 8) == 0 &&
                   plat_fs_write_all("B:/MCPUPD/STATE2", (const uint8_t *)"MCPUPD1\n", 8) == 0,
                   "a torn journal is stored");
            mcp_update_used = 0;
            mcp_update_boot();
            expect(mcp_update_used == 1 && strcmp(mcp_update_state, "RECOVERY_REQUIRED") == 0,
                   "a torn journal stays in recovery");
            expect(plat_fs_read("B:/ML/MODULES/LUA.MO", 0, back, 4, &got) == 0 && got == 4 && memcmp(back, oldmod, 4) == 0,
                   "a torn journal does not change the live module");
        }
    }
    plat_fs_remove("B:/ML/MODULES/LUA.MO");
    plat_fs_remove("B:/ML/MODULES/LUA.BAK");
    plat_fs_remove("B:/DCIM/EVIL.JPG");
    plat_fs_remove("B:/MCPUPD/STATE");
    plat_fs_remove("B:/MCPUPD/STATE2");
    plat_fs_remove("B:/MCPUPD");
    plat_fs_remove("B:/ML/MODULES");
    plat_fs_remove("B:/ML");
    mcp_update_used = 0;
    mcp_update_state[0] = 0;
}

/* Stages pkg, verifies it and keeps the reply in json. 1 = verified. */
static int stage_and_verify(const char *kind, const uint8_t *pkg, int n, char id[80], char digest[65], char *json, int cap)
{
    static int op;
    char args[128], grant[128], req[768], name[16];
    int tick;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    plat_set_profile(4);
    snprintf(args, sizeof(args), "{\"kind\":\"%s\",\"manifest\":{\"total_bytes\":\"%d\"}}", kind, n);
    snprintf(name, sizeof(name), "sp%d", ++op);
    make_grant(name, "ml_update_begin", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":920,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"%s\",\"grant\":\"%s\"}}}", args, name, grant);
    rpc(req, json, cap);
    copy_json_str(json, "\"update_id\":\"", id, 80);
    digest[0] = 0;
    if (!id[0] || stage_update_bytes(pkg, (uint32_t)n) < 0) return 0;
    snprintf(args, sizeof(args), "{\"update_id\":\"%s\"}", id);
    snprintf(name, sizeof(name), "sp%d", ++op);
    make_grant(name, "ml_update_verify", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":921,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_verify\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"%s\",\"grant\":\"%s\"}}}", args, name, grant);
    rpc(req, json, cap);
    copy_json_str(json, "\"plan_digest\":\"", digest, 65);
    return digest[0] != 0;
}

static int card_is(const char *path, const char *body)
{
    uint8_t back[32];
    uint32_t got = 0;
    return plat_fs_read(path, 0, back, sizeof(back), &got) == 0 && got == strlen(body) && !memcmp(back, body, got);
}

static void test_signed_packages(void)
{
    extern int fake_rawusb, fake_probe_loads;
    static const char *const core[] = {"ML/MODULES/5D4_133.SYM", "AUTOEXEC.BIN"};
    static const char *const core_new[] = {"new symbols", "new core"};
    static const char *const swapped[] = {"AUTOEXEC.BIN", "ML/MODULES/5D4_133.SYM"};
    static const char *const mods[] = {"ML/MODULES/LUA.MO", "ML/MODULES/RAW.MO"};
    static const char *const mods_new[] = {"new lua", "new raw"};
    static const char *const probe[] = {"ML/MODULES/RAWPROBE.MO"};
    static const char *const probe_body[] = {"probe"};
    static const char *const made[] = {"B:/ML/MODULES/LUA.MO", "B:/ML/MODULES/LUA.BAK", "B:/ML/MODULES/RAW.MO",
        "B:/ML/MODULES/RAW.BAK", "B:/ML/MODULES/5D4_133.SYM", "B:/ML/MODULES/5D4_133.BAK", "B:/AUTOEXEC.BIN",
        "B:/AUTOEXEC.BAK", "B:/MCPUPD/STATE", "B:/MCPUPD/STATE2", "B:/MCPUPD", "B:/ML/MODULES", "B:/ML"};
    uint8_t pkg[2048];
    char json[4096], req[768], grant[128], args[256], id[80], digest[65];
    int n, i, len;
    unsigned u;
#define FINISH(tool, op) do { snprintf(args, sizeof(args), "{\"update_id\":\"%s\",\"plan_digest\":\"%s\"}", id, digest); GRANTED(tool, args, op); } while (0)
#define ROLLBACK(op) do { snprintf(args, sizeof(args), "{\"update_id\":\"%s\",\"dry_run\":false}", id); GRANTED("ml_update_rollback", args, op); } while (0)
#define STAGE(kind) stage_and_verify(kind, pkg, n, id, digest, json, sizeof(json))
    plat_set_writes_unlocked(1);
    plat_lv_disable();
    plat_fs_mkdir("B:/ML");
    plat_fs_mkdir("B:/ML/MODULES");
    plat_fs_write_all("B:/ML/MODULES/LUA.MO", (const uint8_t *)"old lua", 7);
    plat_fs_write_all("B:/ML/MODULES/RAW.MO", (const uint8_t *)"old raw", 7);
    plat_fs_write_all("B:/ML/MODULES/5D4_133.SYM", (const uint8_t *)"old symbols", 11);
    plat_fs_write_all("B:/AUTOEXEC.BIN", (const uint8_t *)"old core", 8);

    /* Unsigned, wrongly signed, altered, wrong build, wrong start. */
    n = build_package(pkg, sizeof(pkg), "module", 2, mods, mods_new, "host-sim", mcp_boot_id);
    len = n;
    n = len - 32;
    expect(!STAGE("module") && strstr(json, "\"isError\":true"), "a package without a signature is rejected");
    n = len;
    memset(pkg + n - 32, 0, 32);
    expect(!STAGE("module") && strstr(json, "signature mismatch"), "an empty signature is rejected");
    {
        uint8_t other[32];
        memset(other, 0x5a, sizeof(other));
        hmac_sha256(other, 32, pkg, (uint32_t)n - 32, pkg + n - 32);
        expect(!STAGE("module") && strstr(json, "signature mismatch"), "a package signed with another key is rejected");
    }
    hmac_bytes(pkg, (uint32_t)n - 32, pkg + n - 32);
    pkg[n - 33] ^= 1;
    expect(!STAGE("module") && strstr(json, "signature mismatch"), "an altered file is rejected");
    pkg[n - 33] ^= 1;
    pkg[20] ^= 1;
    expect(!STAGE("module") && strstr(json, "signature mismatch"), "an altered manifest is rejected");
    n = build_package(pkg, sizeof(pkg), "module", 2, mods, mods_new, "other-build", mcp_boot_id);
    expect(!STAGE("module") && strstr(json, "running build"), "a package for another build is rejected");
    n = build_package(pkg, sizeof(pkg), "module", 2, mods, mods_new, "host-sim", "boot-earlier");
    expect(!STAGE("module") && strstr(json, "another camera start"), "a package from before a restart is rejected");
    n = build_package(pkg, sizeof(pkg), "core", 1, core + 1, core_new + 1, "host-sim", mcp_boot_id);
    expect(!STAGE("core") && strstr(json, "5D4_133.SYM"), "a core without its symbols is rejected");
    n = build_package(pkg, sizeof(pkg), "core", 2, swapped, core_new, "host-sim", mcp_boot_id);
    expect(!STAGE("core") && strstr(json, "5D4_133.SYM"), "a core before its symbols is rejected");
    n = build_package(pkg, sizeof(pkg), "module", 1, core, core_new, "host-sim", mcp_boot_id);
    expect(!STAGE("module") && strstr(json, "not an allowed"), "symbols without a core are rejected");

    /* rawusb missing or busy. */
    n = build_package(pkg, sizeof(pkg), "module", 2, mods, mods_new, "host-sim", mcp_boot_id);
    fake_rawusb = 0;
    expect(!STAGE("module") && strstr(json, "rawusb.mo is not loaded"), "verify needs rawusb");
    fake_rawusb = 1;
    expect(STAGE("module"), "the package verifies with rawusb");
    fake_rawusb = 0;
    FINISH("ml_update_commit", "sq1");
    expect(strstr(json, "rawusb.mo is not loaded") != NULL, "commit needs rawusb");
    fake_rawusb = 2;
    FINISH("ml_update_commit", "sq2");
    expect(strstr(json, "previous files are on the card") && card_is("B:/ML/MODULES/LUA.MO", "old lua"), "a busy rawusb changes nothing");
    fake_rawusb = 1;

    /* The file on the card is swapped between verify and commit. */
    n = build_package(pkg, sizeof(pkg), "module", 2, mods, mods_new, "host-sim", mcp_boot_id);
    expect(STAGE("module"), "package verifies");
    n = build_package(pkg, sizeof(pkg), "module", 2, mods, core_new, "host-sim", mcp_boot_id);
    stage_update_bytes(pkg, (uint32_t)n);
    FINISH("ml_update_commit", "sq3");
    expect(strstr(json, "changed after it was verified") && card_is("B:/ML/MODULES/LUA.MO", "old lua"), "commit checks the bytes again");

    /* Two modules in one package, then the same package again. */
    n = build_package(pkg, sizeof(pkg), "module", 2, mods, mods_new, "host-sim", mcp_boot_id);
    expect(STAGE("module"), "module package verifies");
    FINISH("ml_probe_load", "sq4");
    expect(strstr(json, "use ml_probe_load for a probe") != NULL, "an install cannot be loaded as a probe");
    FINISH("ml_update_commit", "sq5");
    expect(strstr(json, "INSTALLED_PENDING_BOOT") && card_is("B:/ML/MODULES/LUA.MO", "new lua") &&
           card_is("B:/ML/MODULES/RAW.MO", "new raw") && card_is("B:/ML/MODULES/LUA.BAK", "old lua"), "both modules are installed");
    ROLLBACK("sq6");
    expect(card_is("B:/ML/MODULES/LUA.MO", "old lua") && card_is("B:/ML/MODULES/RAW.MO", "old raw"), "both modules roll back");
    expect(!STAGE("module") && strstr(json, "already used"), "a replayed package is rejected");

    /* Core and symbols move together. */
    n = build_package(pkg, sizeof(pkg), "core", 2, core, core_new, "host-sim", mcp_boot_id);
    expect(STAGE("core"), "core package verifies");
    fake_rawusb = 3;
    FINISH("ml_update_commit", "sq7");
    expect(strstr(json, "previous files are on the card") && card_is("B:/AUTOEXEC.BIN", "old core") &&
           card_is("B:/ML/MODULES/5D4_133.SYM", "old symbols"), "half a core update puts the old pair back");
    fake_rawusb = 1;
    n = build_package(pkg, sizeof(pkg), "core", 2, core, core_new, "host-sim", mcp_boot_id);
    expect(STAGE("core"), "a new core package verifies");
    FINISH("ml_update_commit", "sq8");
    expect(strstr(json, "INSTALLED_PENDING_BOOT") && card_is("B:/AUTOEXEC.BIN", "new core") &&
           card_is("B:/ML/MODULES/5D4_133.SYM", "new symbols") && card_is("B:/AUTOEXEC.BAK", "old core"), "the pair is installed");
    ROLLBACK("sq9");
    expect(card_is("B:/AUTOEXEC.BIN", "old core") && card_is("B:/ML/MODULES/5D4_133.SYM", "old symbols"), "the pair rolls back");

    /* A mixed card is named file by file. */
    n = build_package(pkg, sizeof(pkg), "core", 2, core, core_new, "host-sim", mcp_boot_id);
    expect(STAGE("core"), "core package verifies again");
    FINISH("ml_update_commit", "sr1");
    plat_fs_remove("B:/AUTOEXEC.BAK");
    ROLLBACK("sr2");
    expect(strstr(json, "RECOVERY_REQUIRED") != NULL, "a missing backup needs recovery");
    CALL("ml_update_status", "{\"update_id\":\"\"}", "");
    snprintf(args, sizeof(args), "{\"update_id\":\"%s\"}", id);
    CALL("ml_update_status", args, "");
    expect(strstr(json, "5D4_133.SYM\",\"on_card\":\"previous\"") && strstr(json, "AUTOEXEC.BIN\",\"on_card\":\"new\""),
           "status says what is on the card");
    mcp_update_used = 0;
    mcp_update_state[0] = 0;
    plat_fs_remove("B:/MCPUPD/STATE");
    plat_fs_remove("B:/MCPUPD/STATE2");

    /* Test code. */
    n = build_package(pkg, sizeof(pkg), "probe", 1, mods, mods_new, "host-sim", mcp_boot_id);
    expect(!STAGE("probe") && strstr(json, "only RAWPROBE.MO"), "a probe package holds only the probe");
    n = build_package(pkg, sizeof(pkg), "probe", 1, probe, probe_body, "host-sim", mcp_boot_id);
    expect(STAGE("probe"), "probe package verifies");
    FINISH("ml_update_commit", "ss1");
    expect(strstr(json, "use ml_probe_load for a probe") && !plat_fs_exists("B:/ML/MODULES/RAWPROBE.MO"), "a probe is not installed");
    plat_set_profile(3);
    FINISH("ml_probe_load", "ss2");
    expect(strstr(json, "\"isError\":true") && fake_probe_loads == 0, "a probe needs the highest profile");
    plat_set_profile(4);
    snprintf(args, sizeof(args), "{\"update_id\":\"%s\",\"plan_digest\":\"%s\"}", id, digest);
    CALL("ml_probe_load", args, ",\"_mcp\":{\"op_id\":\"ss3\"}");
    expect(strstr(json, "\"isError\":true") && fake_probe_loads == 0, "a probe needs an operator grant");
    FINISH("ml_probe_load", "ss4");
    expect(strstr(json, "\"loaded\":true") && fake_probe_loads == 1, "the probe is loaded");
    expect(!STAGE("probe") && strstr(json, "already used"), "a replayed probe is rejected");
    n = build_package(pkg, sizeof(pkg), "probe", 1, probe, probe_body, "host-sim", mcp_boot_id);
    expect(STAGE("probe"), "a second probe verifies");
    fake_rawusb = 4;
    FINISH("ml_probe_load", "ss5");
    expect(strstr(json, "still holds a buffer or hook") && fake_probe_loads == 1, "a probe in use is kept");
    fake_rawusb = 1;
    /* Upload, install, refusal and rollback over and over keep no memory. */
    {
        uint8_t out[2048];
        uint32_t got, rc;
        int round, held = 0;
        char op[16];
        plat_set_profile(3);
        for (round = 0; round < 60; round++) {
            for (i = 0; i < 1001; i++) plat_now_ms();     /* fresh rate window */
            n = build_package(pkg, sizeof(pkg), "module", 2, mods, mods_new, "host-sim", mcp_boot_id);
            expect(STAGE("module"), "a repeated package verifies");
            snprintf(op, sizeof(op), "rc%d", round);
            FINISH("ml_update_commit", op);
            expect(strstr(json, "\"installed\":true") != NULL, "a repeated install works");
            snprintf(op, sizeof(op), "rb%d", round);
            ROLLBACK(op);
            expect(strstr(json, "ROLLED_BACK") != NULL, "a repeated rollback works");
            expect(!STAGE("module") && strstr(json, "already used"), "a repeated replay is refused");
            n = build_package(pkg, sizeof(pkg), "module", 2, mods, mods_new, "host-sim", mcp_boot_id);
            pkg[n - 33] ^= 1;
            expect(!STAGE("module") && strstr(json, "signature mismatch"), "a repeated altered package is refused");
            mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, out, sizeof(out), &got, &rc);
            mcp_worker_housekeeping();
            if (!round) held = plat_host_live_allocs();
        }
        expect(plat_host_live_allocs() == held, "60 rounds of installs hold no more memory than one");
        plat_set_profile(4);
    }
    for (i = 0, u = 0; u < sizeof(made) / sizeof(made[0]); u++) {
        plat_fs_remove(made[u]);
        i += plat_fs_exists(made[u]);
    }
    expect(i == 0, "package test cleans up");
    mcp_update_used = 0;
}

static void test_wire_submit_fetch(void)
{
    const char *msg = "{\"jsonrpc\":\"2.0\",\"id\":13,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_state\",\"arguments\":{}}}";
    uint8_t out[4096];
    uint32_t out_len = 0, rc = 0;
    uint32_t n = (uint32_t)strlen(msg);
    expect(mcp_wire(MCP_SUB_SUBMIT, 7, n, 0, 0, (const uint8_t *)msg, n, out, sizeof(out), &out_len, &rc) == 0, "submit");
    expect(mcp_wire(MCP_SUB_FETCH, 7, 0, 4096, 0, NULL, 0, out, sizeof(out), &out_len, &rc) == 0, "fetch");
    expect(out_len > 24 && out[0] == 'M' && out[1] == 'L', "fetch frame");
    expect(mcp_wire(MCP_SUB_ACK, 7, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc) == 0, "ack");
}

static void test_slot_lease_memory(void)
{
    const char *msg = "{\"jsonrpc\":\"2.0\",\"id\":14,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_state\",\"arguments\":{}}}";
    uint8_t out[4096];
    uint32_t out_len = 0, rc = 0;
    uint32_t n = (uint32_t)strlen(msg);
    expect(mcp_wire(MCP_SUB_GOODBYE, 0, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc) == 0, "goodbye");
    expect(mcp_slots == NULL, "goodbye frees the request slots");
    expect(mcp_wire(MCP_SUB_SUBMIT, 8, n, 0, 0, (const uint8_t *)msg, n, out, sizeof(out), &out_len, &rc) < 0,
           "submit refused without a lease");
    mcp_host_failpoint = 7;
    mcp_host_fail_skip = 0;
    expect(mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc) < 0 && rc == PTP_RC_BUSY,
           "hello reports busy when slots cannot be allocated");
    expect(!mcp_lease_active && mcp_slots == NULL, "failed hello opens no lease");
    expect(mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc) == 0 && mcp_slots != NULL,
           "hello allocates the request slots");
    expect(mcp_wire(MCP_SUB_SUBMIT, 8, n, 0, 0, (const uint8_t *)msg, n, out, sizeof(out), &out_len, &rc) == 0,
           "submit after hello");
    mcp_worker_poll();
    expect(mcp_wire(MCP_SUB_FETCH, 8, 0, 4096, 0, NULL, 0, out, sizeof(out), &out_len, &rc) == 0 && out_len > 24,
           "fetch after hello");
    mcp_wire(MCP_SUB_ACK, 8, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc);
    expect(((uintptr_t)mcp_slots[0].payload & 31u) == 0 && ((uintptr_t)mcp_slots[1].payload & 31u) == 0,
           "slot payloads start on a cache line");
    {
        uint32_t brc = 0;
        expect(mcp_submit_begin(9, n, &brc) != NULL, "submit data phase opens");
        mcp_submit_end(9, n, 0);
        expect(mcp_submit_begin(9, n, &brc) != NULL, "a failed data phase does not use up its request id");
        mcp_submit_end(9, n, 0);
    }
    mcp_lease_active = 0;
    mcp_worker_poll();
    expect(mcp_slots == NULL, "housekeeping frees the slots once the lease has ended");
    expect(mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, out, sizeof(out), &out_len, &rc) == 0 && mcp_slots != NULL,
           "hello after a released lease allocates the slots again");
}

static void test_bulk_read_etag(void)
{
    static uint8_t data[40000];
    static uint8_t out[MCP_BULK_CHUNK];
    uint8_t hello[2048];
    char json[2048];
    const char *p;
    uint32_t out_len = 0, rc = 0, handle = 0;
    int i;
    for (i = 0; i < 1001; i++) plat_now_ms();
    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
    for (i = 0; i < (int)sizeof(data); i++) data[i] = (uint8_t)(i * 7 + 1);
    plat_fs_write_all("B:/DCIM/DL.BIN", data, sizeof(data));
    rpc("{\"jsonrpc\":\"2.0\",\"id\":470,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/DL.BIN\",\"length\":256}}}", json, sizeof(json));
    p = strstr(json, "\"bulk_handle\":");
    expect(p != NULL, "download handle issued");
    if (!p) return;
    handle = (uint32_t)strtoul(p + 14, NULL, 10);
    expect(mcp_wire(MCP_SUB_BULK_READ, handle, 0, 0, 4096, NULL, 0, out, sizeof(out), &out_len, &rc) == 0 &&
           out_len == 4096 && memcmp(out, data, 4096) == 0, "first chunk");
    /* A content change with a new mtime invalidates the transfer immediately. */
    plat_fs_write_chunk("B:/DCIM/DL.BIN", 100, (const uint8_t *)"XY", 2);
    expect(mcp_wire(MCP_SUB_BULK_READ, handle, 4096, 0, 4096, NULL, 0, out, sizeof(out), &out_len, &rc) < 0,
           "middle chunk rejects changed mtime");
    expect(mcp_wire(MCP_SUB_BULK_READ, handle, 36000, 0, 4096, NULL, 0, out, sizeof(out), &out_len, &rc) < 0,
           "end-of-file chunk re-checks the etag");
    /* After a mutation through the service the next chunk re-checks too. */
    plat_fs_write_all("B:/DCIM/DL.BIN", data, sizeof(data));
    rpc("{\"jsonrpc\":\"2.0\",\"id\":471,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/DL.BIN\",\"length\":256}}}", json, sizeof(json));
    p = strstr(json, "\"bulk_handle\":");
    expect(p != NULL, "second download handle issued");
    if (!p) return;
    handle = (uint32_t)strtoul(p + 14, NULL, 10);
    expect(mcp_wire(MCP_SUB_BULK_READ, handle, 0, 0, 4096, NULL, 0, out, sizeof(out), &out_len, &rc) == 0 &&
           out_len == 4096, "second handle first chunk");
    mcp_mutation_seq++;
    plat_fs_write_chunk("B:/DCIM/DL.BIN", 100, (const uint8_t *)"XY", 2);
    expect(mcp_wire(MCP_SUB_BULK_READ, handle, 8192, 0, 4096, NULL, 0, out, sizeof(out), &out_len, &rc) < 0,
           "chunk after a service mutation re-checks the etag");
    /* Unchanged file: every chunk reads, the last one short. */
    plat_fs_write_all("B:/DCIM/DL.BIN", data, sizeof(data));
    rpc("{\"jsonrpc\":\"2.0\",\"id\":472,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/DL.BIN\",\"length\":256}}}", json, sizeof(json));
    p = strstr(json, "\"bulk_handle\":");
    expect(p != NULL, "third download handle issued");
    if (!p) return;
    handle = (uint32_t)strtoul(p + 14, NULL, 10);
    for (i = 0; i < (int)sizeof(data); i += 4096) {
        uint32_t want = sizeof(data) - (uint32_t)i < 4096 ? sizeof(data) - (uint32_t)i : 4096;
        expect(mcp_wire(MCP_SUB_BULK_READ, handle, (uint32_t)i, 0, 4096, NULL, 0, out, sizeof(out), &out_len, &rc) == 0 &&
               out_len == want && memcmp(out, data + i, want) == 0, "sequential download chunk");
    }
    plat_fs_remove("B:/DCIM/DL.BIN");
}

static mcp_handle *patch_begin(int id, const char *op, const char *ranges, char *json, int cap)
{
    char etag[64], args[512], req[1024];
    const char *idp;
    char upid[MCP_ID_MAX];
    int n = 0;
    if (grab_etag("/DCIM/PR.BIN", etag, sizeof(etag)) < 0) return NULL;
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/PR.BIN\",\"mode\":\"patch\",\"size\":\"4\",\"expected_etag\":\"%s\",\"ranges\":%s}", etag, ranges);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"%s\"}}}", id, args, op);
    rpc(req, json, cap);
    idp = strstr(json, "up-");
    if (!idp) return NULL;
    while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(upid)) {
        upid[n] = idp[n];
        n++;
    }
    upid[n] = 0;
    return mcp_handle_find_str(upid);
}

static void test_patch_ranges(void)
{
    char json[4096];
    uint8_t hello[2048];
    uint32_t out_len = 0, rc = 0;
    mcp_handle *h;
    int i;
    for (i = 0; i < 1001; i++) plat_now_ms();
    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
    plat_fs_write_all("B:/DCIM/PR.BIN", (const uint8_t *)"0123456789", 10);
    /* Escaped digits are digits: "\u0035" is offset 5, not 0. */
    h = patch_begin(480, "pr1", "[{\"offset\":\"\\u0035\",\"length\":\"2\"},{\"length\":\"2\",\"offset\":\"8\"}]", json, sizeof(json));
    expect(h != NULL && h->range_n == 2 && h->range_off[0] == 5 && h->range_len[0] == 2 &&
           h->range_off[1] == 8 && h->range_len[1] == 2, "patch ranges parse per object");
    if (h) mcp_handle_release(h);
    /* A range without a length must not borrow the next range's length. */
    h = patch_begin(481, "pr2", "[{\"offset\":\"1\"},{\"offset\":\"6\",\"length\":\"4\"}]", json, sizeof(json));
    expect(h == NULL && strstr(json, "missing required field") != NULL, "patch range missing length rejected");
    if (h) mcp_handle_release(h);
    h = patch_begin(482, "pr3", "[{\"offset\":\"1\",\"length\":\"2\",\"extra\":\"3\"}]", json, sizeof(json));
    expect(h == NULL && strstr(json, "unknown input field") != NULL, "patch range unknown key rejected");
    if (h) mcp_handle_release(h);
    h = patch_begin(483, "pr4", "[{\"offset\":\"1\",\"length\":\"0\"}]", json, sizeof(json));
    expect(h == NULL && strstr(json, "patch range rejected") != NULL, "zero-length patch range rejected");
    if (h) mcp_handle_release(h);
    plat_fs_remove("B:/DCIM/PR.BIN");
}

static void test_module_guard(void)
{
    char json[4096], req[1024], grant[96];
    uint8_t hello[2048];
    uint32_t out_len = 0, rc = 0;
    int i;
    const char *args = "{\"module_id\":\"mcpusb\"}";
    for (i = 0; i < 1001; i++) plat_now_ms();
    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    make_grant("mg1", "ml_module_disable", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":490,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_module_disable\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"mg1\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "cannot disable the active MCP module") != NULL, "the MCP module cannot be disabled over USB");
    args = "{\"module_id\":\"lua\"}";
    make_grant("mg2", "ml_module_disable", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":491,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_module_disable\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"mg2\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"apply\":\"next_boot\"") != NULL, "another module can still be disabled");
    args = "{\"module_id\":\"lua\"}";
    make_grant("mg3", "ml_module_enable", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":492,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_module_enable\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"mg3\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    args = "{\"module_id\":\"this_name_is_too_long\"}";
    make_grant("mg4", "ml_module_remove", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":493,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_module_remove\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"mg4\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "OUT_OF_RANGE") != NULL && strstr(json, "\"plan\"") == NULL, "an overlong module_id is rejected, not planned");
}

static void test_review12_adversarial(void)
{
    char json[4096];
    char args[360];
    char grant[96];
    char req[800];
    char id[80];
    int tick, i, used = 0;
    const char *p;

    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    plat_set_writes_unlocked(1);
    plat_set_profile(4);

    plat_fs_write_all("B:/DCIM/ETAG0.BIN", (const uint8_t *)"E0", 2);
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/ETAG0.BIN\",\"expected_etag\":\"\"}");
    make_grant("etag0", "fs_delete", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":580,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"etag0\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "expected_etag is required") != NULL, "delete rejects an empty etag");
    expect(plat_fs_exists("B:/DCIM/ETAG0.BIN"), "an empty etag does not delete the file");
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/ETAG0.BIN\",\"new_path\":\"/DCIM/ETAG1.BIN\",\"expected_etag\":\"\"}");
    make_grant("etag1", "fs_rename", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":581,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_rename\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"etag1\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "expected_etag is required") != NULL, "rename rejects an empty etag");
    expect(plat_fs_exists("B:/DCIM/ETAG0.BIN"), "an empty rename etag leaves the source");
    snprintf(args, sizeof(args), "{\"src_volume\":\"sd\",\"src_path\":\"/DCIM/ETAG0.BIN\",\"dst_volume\":\"sd\",\"dst_path\":\"/DCIM/ETAG1.BIN\",\"expected_etag\":\"\"}");
    make_grant("etag2", "fs_move", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":582,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_move\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"etag2\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "expected_etag is required") != NULL, "move rejects an empty etag");
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/ETAG0.BIN\",\"size\":\"1\",\"expected_etag\":\"\"}");
    make_grant("etag3", "fs_truncate", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":583,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_truncate\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"etag3\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "expected_etag is required") != NULL, "truncate rejects an empty etag");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":584,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/README.TXT\",\"length\":8}}}", json, sizeof(json));
    expect(strstr(json, "\"hex\"") != NULL, "fs_read still allows an omitted etag");

    rpc("{\"jsonrpc\":\"2.0\",\"id\":585,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[[\"iso\"]]}}}", json, sizeof(json));
    expect(strstr(json, "array item must be string") != NULL, "nested arrays are not string items");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":586,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"best_effort\",\"changes\":[{\"key\":\"iso\",\"value\":2147483648}]},\"_mcp\":{\"op_id\":\"batchov\"}}}", json, sizeof(json));
    expect(strstr(json, "does not fit in 32 bits") != NULL, "a batch integer above int32 is rejected");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":587,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"iso\",\"value\":\"100\",\"expected_revision\":2147483648},\"_mcp\":{\"op_id\":\"revov\"}}}", json, sizeof(json));
    expect(strstr(json, "OUT_OF_RANGE") != NULL || strstr(json, "expected_revision") != NULL, "expected_revision above int32 is rejected");

    for (i = 0; i < 12; i++) {
        const char *idp;
        char oid[64];
        int n = 0;
        rpc("{\"jsonrpc\":\"2.0\",\"id\":588,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/README.TXT\",\"length\":8}}}", json, sizeof(json));
        expect(strstr(json, "no free handles") == NULL, "small reads keep a live handle until close");
        idp = strstr(json, "obj-");
        if (idp) {
            while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(oid)) {
                oid[n] = idp[n];
                n++;
            }
            oid[n] = 0;
            snprintf(args, sizeof(args), "{\"object_id\":\"%s\"}", oid);
            snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":5881,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_transfer_close\",\"arguments\":%s}}", args);
            rpc(req, json, sizeof(json));
        }
    }
    used = 0;
    for (i = 0; i < MCP_HANDLES; i++) if (mcp_handles[i].used) used++;
    expect(used < MCP_HANDLES, "closed read handles are reclaimed");

    rpc("{\"jsonrpc\":\"2.0\",\"id\":589,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_list\",\"arguments\":{\"limit\":1}}}", json, sizeof(json));
    expect(strstr(json, "\"next_cursor\":\"1\"") != NULL, "sensors_list honors limit");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":590,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_list\",\"arguments\":{\"limit\":1,\"scope\":\"module\"}}}", json, sizeof(json));
    expect(strstr(json, "module.") != NULL && strstr(json, "\"next_cursor\"") != NULL, "ml_settings_list honors scope and limit");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":5901,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_list\",\"arguments\":{\"module_id\":\"lua\",\"limit\":32}}}", json, sizeof(json));
    expect(strstr(json, "\"settings\":[]") != NULL && strstr(json, "not namespaced by module_id") != NULL, "ml_settings_list does not pretend module_id namespaces settings");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":5902,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_list\",\"arguments\":{\"limit\":1}}}", json, sizeof(json));
    expect(strstr(json, "\"next_cursor\":\"1\"") != NULL, "canon_settings_list next cursor is the following index");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":5903,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_list\",\"arguments\":{\"limit\":1,\"cursor\":\"1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"key\":\"") != NULL && strstr(json, "\"next_cursor\":\"2\"") != NULL, "canon_settings_list page 2 is not skipped");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":591,\"method\":\"tools/call\",\"params\":{\"name\":\"diag_logs\",\"arguments\":{\"level\":\"error\"}}}", json, sizeof(json));
    expect(strstr(json, "\"records\":[]") != NULL, "diag_logs honors a non-info level");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":592,\"method\":\"tools/call\",\"params\":{\"name\":\"video_status\",\"arguments\":{\"recording_id\":\"rec-9\"}}}", json, sizeof(json));
    expect(strstr(json, "recording_id does not match") != NULL, "video_status honors recording_id");

    {
        const char *begin_args = "{\"kind\":\"module\",\"manifest\":{\"total_bytes\":\"4\"}}";
        make_grant("ab0", "ml_update_begin", begin_args, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":593,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"ab0\",\"grant\":\"%s\"}}}", begin_args, grant);
        rpc(req, json, sizeof(json));
        p = strstr(json, "\"update_id\":\"");
        expect(p != NULL, "abort test stages an update");
        if (p) {
            p += 13;
            for (i = 0; p[i] && p[i] != '"' && i + 1 < (int)sizeof(id); i++) id[i] = p[i];
            id[i] = 0;
            snprintf(args, sizeof(args), "{\"update_id\":\"up-0-0\"}");
            make_grant("ab2", "ml_update_abort", args, grant);
            snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":595,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_abort\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"ab2\",\"grant\":\"%s\"}}}", args, grant);
            rpc(req, json, sizeof(json));
            expect(strstr(json, "no staged update") != NULL, "abort rejects a mismatched update_id");
            expect(mcp_update_used == 1, "a mismatched abort leaves the staged update");
            snprintf(args, sizeof(args), "{\"update_id\":\"%s\"}", id);
            make_grant("ab3", "ml_update_abort", args, grant);
            snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":596,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_abort\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"ab3\",\"grant\":\"%s\"}}}", args, grant);
            rpc(req, json, sizeof(json));
            expect(strstr(json, "ABORTED") != NULL || mcp_update_used == 0, "abort with the matching id discards staging");
        }
    }

    rpc("{\"jsonrpc\":\"2.0\",\"id\":597,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_info\",\"arguments\":{},\"_mcp\":\"nope\"}}", json, sizeof(json));
    expect(strstr(json, "_mcp must be an object") != NULL, "a non-object _mcp envelope is rejected");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":598,\"method\":\"tools/call\",\"params\":{\"name\":\"ram_alloc\",\"arguments\":{\"size\":16,\"label\":\"badg\"},\"_mcp\":{\"op_id\":\"badenv\",\"grant\":1}}}", json, sizeof(json));
    expect(strstr(json, "field must be string") != NULL, "a malformed _mcp grant type is rejected");
    plat_set_profile(4);
    mcp_host_profile = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":599,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_info\",\"arguments\":{}}}", json, sizeof(json));
    expect(mcp_host_profile < 0, "omitted profile does not keep a prior host profile");

    {
        char root_etag[48];
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        nonce_reset();
        plat_fs_mkdir("B:/ML");
        plat_fs_mkdir("B:/ML/MODULES");
        plat_fs_mkdir("B:/TMPDEL");
        plat_fs_write_all("B:/TMPDEL/BOOT.FIR", (const uint8_t *)"FW", 2);
        expect(grab_etag("/TMPDEL", root_etag, sizeof(root_etag)) == 0, "directory etag before a recursive delete");
        snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/TMPDEL\",\"recursive\":true,\"confirm_plan\":true,\"expected_etag\":\"%s\"}", root_etag);
        make_grant("rmroot", "fs_delete", args, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":600,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rmroot\",\"grant\":\"%s\"}}}", args, grant);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "protected path") != NULL, "recursive delete refuses a protected descendant");
        expect(plat_fs_exists("B:/TMPDEL/BOOT.FIR") && plat_fs_exists("B:/ML/MODULES"), "protected descendants survive a recursive delete");
        snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/ML\",\"expected_etag\":\"0\"}");
        make_grant("rmml", "fs_delete", args, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":601,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rmml\",\"grant\":\"%s\"}}}", args, grant);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "protected path") != NULL, "direct delete of /ML is refused");
        expect(plat_fs_exists("B:/ML"), "the ML directory remains");
    }

    {
        char root_etag[48];
        char cur[40];
        const char *cp;
        int n = 0;
        for (tick = 0; tick < 1001; tick++) plat_now_ms();
        nonce_reset();
        plat_host_reset_fs();
        plat_set_writes_unlocked(1);
        plat_set_profile(4);
        plat_fs_mkdir("B:/PAGE");
        expect(grab_etag("/", root_etag, sizeof(root_etag)) == 0, "fresh root etag");
        snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/\",\"recursive\":true,\"expected_etag\":\"%s\"}", root_etag);
        make_grant("rmslash", "fs_delete", args, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":602,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_delete\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"rmslash\",\"grant\":\"%s\"}}}", args, grant);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "PERMISSION_DENIED") && strstr(json, "protected path"),
               "volume root is protected before recursive delete planning");
        expect(plat_fs_exists("B:/PAGE"), "root children survive rejected deletion");
        rpc("{\"jsonrpc\":\"2.0\",\"id\":603,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/\",\"limit\":1}}}", json, sizeof(json));
        cp = strstr(json, "\"next_cursor\":\"");
        expect(cp != NULL, "root list pages");
        if (cp) {
            cp += 15;
            while (cp[n] && cp[n] != '"' && n + 1 < (int)sizeof(cur)) {
                cur[n] = cp[n];
                n++;
            }
            cur[n] = 0;
            snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM\",\"cursor\":\"%s\"}", cur);
            snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":604,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":%s}}", args);
            rpc(req, json, sizeof(json));
            expect(strstr(json, "does not match this path") != NULL, "a directory cursor cannot be reused on another path");
        }
        rpc("{\"jsonrpc\":\"2.0\",\"id\":605,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/README.TXT\",\"length\":300}}}", json, sizeof(json));
        expect(strstr(json, "integer above maximum") != NULL, "fs_read length above the inline cap is rejected");
        rpc("{\"jsonrpc\":\"2.0\",\"id\":606,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM\",\"cursor\":\"1:1\"}}}", json, sizeof(json));
        expect(strstr(json, "path tag") != NULL, "a directory cursor without a path tag is rejected");
        rpc("{\"jsonrpc\":\"2.0\",\"id\":607,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_import\",\"arguments\":{\"artifact_id\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\",\"dry_run\":true}}}", json, sizeof(json));
        expect(strstr(json, "string exceeds maxLength") == NULL, "a 64-character artifact id is accepted by schema");
        expect(strstr(json, "APPROVAL_REQUIRED") != NULL || strstr(json, "\"dry_run\":true") != NULL || strstr(json, "UNSUPPORTED") != NULL, "a 64-character artifact id reaches import validation");
    }
}

static void test_list_cursor_skips_long_name(void)
{
    char json[2048];
    char req[256];
    char longname[160];
    char cursor[40];
    int n = 0, pages = 0, saw_short = 0;
    plat_host_reset_fs();
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    expect(plat_fs_mkdir("B:/LONGPG") == 0, "long-name page directory");
    expect(plat_fs_write_all("B:/LONGPG/SHORT.BIN", (const uint8_t *)"S", 1) == 0, "short name in the page");
    strcpy(longname, "B:/LONGPG/");
    memset(longname + 10, 'L', 128);
    longname[138] = 0;
    expect(plat_host_plant_name(longname) == 0, "plant a name the list buffer cannot hold");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":640,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/LONGPG\",\"limit\":1}}}", json, sizeof(json));
    while (pages < 8) {
        char *cp;
        pages++;
        if (strstr(json, "SHORT.BIN")) saw_short = 1;
        expect(strstr(json, "LLLL") == NULL, "an overlong name is not emitted");
        cp = strstr(json, "\"next_cursor\":\"");
        if (!cp) break;
        cp += 15;
        n = 0;
        while (cp[n] && cp[n] != '"' && n + 1 < (int)sizeof(cursor)) {
            cursor[n] = cp[n];
            n++;
        }
        cursor[n] = 0;
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/LONGPG\",\"limit\":1,\"cursor\":\"%s\"}}}", 641 + pages, cursor);
        rpc(req, json, sizeof(json));
    }
    expect(saw_short, "paging past an overlong name still returns the short name");
    expect(pages < 8, "an overlong name does not stall the directory cursor");
    {
        char nm[128];
        int i, refused = 0, saw = 0;
        for (i = 0; i < 4; i++) {
            int rc = plat_fs_list("B:/LONGPG", i, nm, (int)sizeof(nm), NULL, NULL, NULL);
            if (rc < 0) refused = 1;
            else if (rc > 0 && strcmp(nm, "SHORT.BIN") == 0) saw = 1;
            else if (rc == 0) break;
        }
        expect(refused, "listing by index refuses an overlong name instead of returning the next entry");
        expect(saw, "the short name is still reachable by its own index");
    }
    plat_host_reset_fs();
}

static void test_review15_followup(void)
{
    mcp_handle *h;
    char json[1024];
    uint8_t payload[200];
    uint8_t out[64];
    uint32_t out_len = 0, rc = 0;
    const char *p;
    uint32_t hid = 0;
    int i;
    plat_fs_mkdir("B:/MCPSTG");
    plat_fs_write_all("B:/MCPSTG/DEF1", (const uint8_t *)"OLD", 3);
    h = mcp_handle_alloc(2);
    expect(h != NULL, "defer test allocates a handle");
    if (h) {
        strncpy(h->stage_path, "B:/MCPSTG/DEF1", sizeof(h->stage_path) - 1);
        mcp_handle_drop(h);
        expect(plat_fs_exists("B:/MCPSTG/DEF1"), "HELLO-style release defers the staging delete");
        mcp_stage_gc();
        expect(!plat_fs_exists("B:/MCPSTG/DEF1"), "worker housekeeping removes deferred staging");
    }
    for (i = 0; i < 200; i++) payload[i] = (uint8_t)i;
    plat_fs_write_all("B:/DCIM/BULK.BIN", payload, 200);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":881,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/BULK.BIN\",\"length\":16}}}", json, sizeof(json));
    p = strstr(json, "\"bulk_handle\":");
    expect(p != NULL, "a long fs_read returns a bulk handle");
    if (p) hid = (uint32_t)atoi(p + 14);
    expect(mcp_wire(MCP_SUB_BULK_READ, hid, 0, 0, 16, NULL, 0, out, sizeof(out), &out_len, &rc) == 0 && rc == PTP_RC_OK, "first bulk chunk checks the etag");
    expect(mcp_wire(MCP_SUB_BULK_READ, hid, 16, 0, 16, NULL, 0, out, sizeof(out), &out_len, &rc) == 0 && rc == PTP_RC_OK, "later bulk chunks reuse the checked etag");
    plat_fs_write_all("B:/DCIM/BULK.BIN", payload, 180);
    expect(mcp_wire(MCP_SUB_BULK_READ, hid, 32, 0, 16, NULL, 0, out, sizeof(out), &out_len, &rc) < 0 || rc != PTP_RC_OK, "a size change fails a later bulk chunk");
}

static void test_review16_followup(void)
{
    char json[1024];
    char args[320];
    char grant[96];
    char req[640];
    const char *p;
    uint32_t hid = 0;
    mcp_handle *h;
    int tick;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    nonce_reset();
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":901,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/README.TXT\",\"length\":8}}}", json, sizeof(json));
    p = strstr(json, "\"bulk_handle\":");
    expect(p != NULL, "a small fs_read still returns a bulk handle");
    if (p) hid = (uint32_t)atoi(p + 14);
    h = mcp_handle_find_id(hid);
    expect(h != NULL && h->used, "a small fs_read keeps the handle open");
    expect(h != NULL && h->etag_checked == 1, "fs_read checks the etag on the worker");
    if (h) {
        const char *idp = strstr(json, "obj-");
        char oid[64];
        int n = 0;
        if (idp) {
            while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(oid)) {
                oid[n] = idp[n];
                n++;
            }
            oid[n] = 0;
            snprintf(args, sizeof(args), "{\"object_id\":\"%s\"}", oid);
            snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":902,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_transfer_close\",\"arguments\":%s}}", args);
            rpc(req, json, sizeof(json));
        }
    }
    snprintf(args, sizeof(args), "{\"mode\":\"C1\"}");
    make_grant("expc1", "camera_exposure_mode_set", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":903,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_exposure_mode_set\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"expc1\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "C1") != NULL || strstr(json, "enum") != NULL || strstr(json, "INVALID") != NULL, "exposure mode C1 is rejected by schema");
}

static void test_weak_etag(void)
{
    char json[1024];
    char before[80], after_tail[80];
    uint8_t body[600];
    int i;
    for (i = 0; i < 600; i++) body[i] = (uint8_t)(i * 3);
    plat_fs_write_all("B:/DCIM/WEAK.BIN", body, 600);
    expect(grab_etag("/DCIM/WEAK.BIN", before, sizeof(before)) == 0, "weak etag is published");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":910,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM\",\"limit\":32}}}", json, sizeof(json));
    expect(strstr(json, "WEAK.BIN") != NULL, "directory list includes the weak-etag file");
    body[599] ^= 0xff;
    plat_fs_write_all("B:/DCIM/WEAK.BIN", body, 600);
    expect(grab_etag("/DCIM/WEAK.BIN", after_tail, sizeof(after_tail)) == 0, "tail change still stats");
    expect(strcmp(before, after_tail) != 0, "changing the last byte changes the weak etag");
}

static void test_every_tool_dispatches(void)
{
    char json[8192];
    char req[320];
    int i;
    int tick;
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    mcp_host_profile = -1;
    expect(mcp_tool_count >= 100, "schema publishes a full tool set");
    for (i = 0; i < mcp_tool_count; i++) {
        const char *name = mcp_tools[i].name;
        if ((i % 30) == 0) {
            for (tick = 0; tick < 1001; tick++) plat_now_ms();
            nonce_reset();
        }
        snprintf(req, sizeof(req),
                 "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":{},\"_mcp\":{\"op_id\":\"disp%d\"}}}",
                 9000 + i, name, i);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "tool has no dispatcher") == NULL, name);
    }
}

static void test_review17_followup(void)
{
    mcp_handle *h;
    uint8_t payload[32];
    uint32_t rc = 0, out_len = 0;
    uint8_t out[8];
    int i;
    char path[32];
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    plat_fs_mkdir("B:/MCPSTG");
    memset(payload, 0x11, 16);
    plat_fs_write_all("B:/MCPSTG/WRAP", payload, 16);
    h = mcp_handle_alloc(2);
    expect(h != NULL, "wrap test allocates an upload handle");
    if (h) {
        strncpy(h->stage_path, "B:/MCPSTG/WRAP", sizeof(h->stage_path) - 1);
        strncpy(h->mode, "create", sizeof(h->mode) - 1);
        h->size = 64;
        h->received = 16;
        memset(payload, 0x5a, sizeof(payload));
        expect(mcp_wire(MCP_SUB_BULK_WRITE, h->id, 0xfffffff0u, 0, 32, payload, 32, out, sizeof(out), &out_len, &rc) < 0,
               "a wrapping bulk replay offset is rejected");
        mcp_handle_release(h);
    }
    mcp_stage_gc();
    for (i = 0; i < 16; i++) {
        snprintf(path, sizeof(path), "B:/MCPSTG/Q%02d", i);
        plat_fs_write_all(path, (const uint8_t *)"Q", 1);
        h = mcp_handle_alloc(2);
        expect(h != NULL, "defer overflow allocates a handle");
        if (!h) break;
        strncpy(h->stage_path, path, sizeof(h->stage_path) - 1);
        mcp_handle_drop(h);
        expect(plat_fs_exists(path), "deferred release does not delete on the PTP path");
    }
    plat_fs_write_all("B:/MCPSTG/QXX", (const uint8_t *)"Z", 1);
    h = mcp_handle_alloc(2);
    if (h) {
        strncpy(h->stage_path, "B:/MCPSTG/QXX", sizeof(h->stage_path) - 1);
        mcp_handle_drop(h);
        expect(plat_fs_exists("B:/MCPSTG/QXX"), "a full defer queue does not delete on the PTP path");
    }
    mcp_stage_gc();
    expect(!plat_fs_exists("B:/MCPSTG/Q00"), "worker gc removes queued staging files");
    if (plat_fs_exists("B:/MCPSTG/QXX")) plat_fs_remove("B:/MCPSTG/QXX");
}

static void test_oversize_minus2(void)
{
    static char json[MCP_JSON_MAX + 1];
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    plat_fs_write_all("B:/DCIM/HUGE.BIN", (const uint8_t *)"H", 1);
    plat_host_mark_oversize("B:/DCIM/HUGE.BIN");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":920,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_stat\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/HUGE.BIN\"}}}", json, sizeof(json));
    expect(strstr(json, "OUT_OF_RANGE") != NULL, "fs_stat reports an oversized file as OUT_OF_RANGE");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":921,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM\",\"limit\":32}}}", json, sizeof(json));
    expect(strstr(json, "HUGE.BIN") != NULL && strstr(json, "file exceeds 32-bit size") != NULL,
           "fs_list reports an oversized child without inventing a size");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":922,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_copy\",\"arguments\":{\"src_volume\":\"sd\",\"src_path\":\"/DCIM/HUGE.BIN\",\"dst_volume\":\"sd\",\"dst_path\":\"/DCIM/HUGE2.BIN\"},\"_mcp\":{\"op_id\":\"ov1\"}}}", json, sizeof(json));
    expect(strstr(json, "OUT_OF_RANGE") != NULL, "fs_copy refuses an oversized source");
    expect(!plat_fs_exists("B:/DCIM/HUGE2.BIN"), "an oversized copy does not create a destination");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":923,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_hash\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/HUGE.BIN\",\"algorithm\":\"sha256\"}}}", json, sizeof(json));
    expect(strstr(json, "OUT_OF_RANGE") != NULL, "fs_hash refuses an oversized file");
    plat_fs_remove("B:/DCIM/HUGE.BIN");
}

/* The dispatcher allows 40 tool calls per 1000 ms of plat_now_ms(). */
static void soak_tick(void)
{
    int t;
    for (t = 0; t < 1001; t++) plat_now_ms();
}

static int handles_in_use(void)
{
    int i, used = 0;
    for (i = 0; i < MCP_HANDLES; i++) if (mcp_handles[i].used) used++;
    return used;
}

/* Design perf target: no growth after 100 open/close cycles or 1,000 read-only calls. */
static void test_soak_no_growth(void)
{
    static const char *calls[] = {
        "{\"jsonrpc\":\"2.0\",\"id\":930,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_state\",\"arguments\":{}}}",
        "{\"jsonrpc\":\"2.0\",\"id\":931,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_read\",\"arguments\":{\"ids\":[\"battery_bars\",\"heap_free\"]}}}",
        "{\"jsonrpc\":\"2.0\",\"id\":932,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_info\",\"arguments\":{}}}",
        "{\"jsonrpc\":\"2.0\",\"id\":933,\"method\":\"tools/call\",\"params\":{\"name\":\"diag_status\",\"arguments\":{}}}",
    };
    char json[8192], args[128], req[512], oid[64];
    int i, base_handles, base_allocs, opened = 0, closed = 0, failed = 0;

    base_handles = handles_in_use();
    base_allocs = plat_host_live_allocs();
    for (i = 0; i < 100; i++) {
        const char *idp;
        int n = 0;
        if (i % 16 == 0) soak_tick();
        rpc("{\"jsonrpc\":\"2.0\",\"id\":934,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/README.TXT\",\"length\":16}}}", json, sizeof(json));
        idp = strstr(json, "obj-");
        if (!idp) {
            failed++;
            continue;
        }
        opened++;
        while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(oid)) {
            oid[n] = idp[n];
            n++;
        }
        oid[n] = 0;
        snprintf(args, sizeof(args), "{\"object_id\":\"%s\"}", oid);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":935,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_transfer_close\",\"arguments\":%s}}", args);
        rpc(req, json, sizeof(json));
        if (strstr(json, "\"ok\":true")) closed++;
    }
    expect(opened == 100 && failed == 0, "100 fs_read calls each return a read handle");
    expect(closed == 100, "100 fs_transfer_close calls succeed");
    expect(handles_in_use() == base_handles, "handle table returns to baseline after 100 cycles");
    expect(plat_host_live_allocs() == base_allocs, "no live allocations remain after 100 cycles");

    for (i = 0; i < 1000; i++) {
        if (i % 32 == 0) soak_tick();
        rpc(calls[i % 4], json, sizeof(json));
    }
    expect(strstr(json, "\"ok\":true") != NULL, "read-only soak calls succeed");
    expect(handles_in_use() == base_handles, "1,000 read-only calls hold no handles");
    expect(plat_host_live_allocs() == base_allocs, "1,000 read-only calls leave no live allocations");
    soak_tick();
}

static void test_grant_provisioning(void)
{
    char secret[2 * MCP_GRANT_KEY_SIZE + 1];
    char token[96], digest[65];
    sha256_hex((const uint8_t *)"{}", 2, digest);
    memset(secret, 'a', sizeof(secret) - 1);
    secret[sizeof(secret) - 1] = 0;
    setenv("CAMERA_MCP_SIM_KEY", secret, 1);
    mcp_load_grant_key();
    expect(mcp_session_key() && mcp_session_key()[31] == 0xaa, "provisioned key loaded");
    make_grant("key-test", "fs_delete", "{}", token);
    secret[0] = 'b';
    setenv("CAMERA_MCP_SIM_KEY", secret, 1);
    mcp_load_grant_key();
    expect(!mcp_grant_ok(token, "key-test", "fs_delete", digest), "mismatched key rejected");

    unsetenv("CAMERA_MCP_SIM_KEY");
    mcp_load_grant_key();
    expect(!mcp_session_key() && !mcp_grant_ok(token, "key-test", "fs_delete", digest),
           "missing key disables grants after reload");
    memset(secret, '0', sizeof(secret) - 1);
    setenv("CAMERA_MCP_SIM_KEY", secret, 1);
    mcp_load_grant_key();
    expect(!mcp_session_key(), "zero key disabled");
    secret[0] = 'a';
    secret[sizeof(secret) - 2] = '!';
    setenv("CAMERA_MCP_SIM_KEY", secret, 1);
    mcp_load_grant_key();
    expect(!mcp_session_key(), "partial read disabled");

    memset(secret, 'a', sizeof(secret) - 1);
    setenv("CAMERA_MCP_SIM_KEY", secret, 1);
    mcp_load_grant_key();
    expect(mcp_grant_ok(token, "key-test", "fs_delete", digest), "matching key accepted");
}

static void test_wire_ram_budget(void)
{
    static uint8_t frame[MCP_FRAME_HEADER + MCP_JSON_MAX];
    static uint8_t copy[MCP_BULK_CHUNK];
    uint8_t small[64];
    uint8_t hello[2048];
    char json[2048];
    char text[80];
    const uint8_t *reply = NULL;
    const char *p;
    uint32_t out_len = 0, rc = 0, handle, size, cursor;
    int i, events = 0;
    for (i = 0; i < 1001; i++) plat_now_ms();
    mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &out_len, &rc);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":720,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_frame\",\"arguments\":{\"format\":\"yuv\"}}}", json, sizeof(json));
    p = strstr(json, "\"bulk_handle\":");
    expect(p != NULL, "yuv frame issues a bulk handle");
    if (!p) return;
    handle = (uint32_t)strtoul(p + 14, NULL, 10);
    p = strstr(json, "\"handle_size\":");
    size = p ? (uint32_t)strtoul(p + 14, NULL, 10) : 0;
    expect(size > sizeof(small), "frame is larger than the reply buffer");
    expect(mcp_wire_ex(MCP_SUB_BULK_READ, handle, 0, 0, size, NULL, 0, small, sizeof(small), &out_len, &reply, &rc) == 0 &&
           out_len == size && reply != small, "bulk read returns the source instead of copying");
    expect(mcp_wire(MCP_SUB_BULK_READ, handle, 0, 0, size, NULL, 0, small, sizeof(small), &out_len, &rc) < 0 && rc == PTP_RC_PARAM,
           "copying bulk read still checks the output capacity");
    expect(mcp_wire(MCP_SUB_BULK_READ, handle, 0, 0, size, NULL, 0, copy, sizeof(copy), &out_len, &rc) == 0 &&
           out_len == size && reply && memcmp(copy, reply, size) == 0, "copied and zero-copy bulk reads match");

    for (i = 0; i < 79; i++) text[i] = '"';
    text[79] = 0;
    cursor = mcp_event_seq;
    for (i = 0; i < 32; i++) mcp_event_push(1, text);
    expect(mcp_wire(MCP_SUB_POLL_EVENTS, cursor, 32, 0, 0, NULL, 0, frame, sizeof(frame), &out_len, &rc) == 0,
           "escaped event poll fits the frame buffer");
    frame[out_len < sizeof(frame) ? out_len : sizeof(frame) - 1] = 0;
    for (p = (const char *)frame + MCP_FRAME_HEADER; (p = strstr(p, "\"seq\":")) != NULL; p++) events++;
    expect(out_len > MCP_FRAME_HEADER && frame[out_len - 1] == '}', "event poll JSON is complete");
    expect(events == 32, "a full poll of escaped events is delivered");
    p = strstr((const char *)frame + MCP_FRAME_HEADER, "\"cursor\":");
    expect(p && strtoul(p + 9, NULL, 10) == cursor + (uint32_t)events, "event cursor resumes after the last event sent");
}

static void test_bulk_buffer(void)
{
    mcp_handle *h, *rd;
    uint32_t rc = 0;
    int i;
    for (i = 0; i < MCP_HANDLES; i++) if (mcp_handles[i].used) mcp_handle_release(&mcp_handles[i]);
    mcp_worker_housekeeping();
    expect(mcp_bulk_rx(16, &rc) == NULL && rc == PTP_RC_ERROR, "no transfer buffer without a write handle");
    rd = mcp_handle_alloc(1);
    expect(rd && mcp_bulk_rx(16, &rc) == NULL, "a read handle does not allocate the transfer buffer");
    mcp_host_failpoint = 7;
    mcp_host_fail_skip = 0;
    h = mcp_handle_alloc(2);
    expect(h == NULL, "a write handle fails cleanly when the transfer buffer cannot be allocated");
    mcp_host_failpoint = 0;
    h = mcp_handle_alloc(2);
    expect(h && mcp_bulk_rx(16, &rc) != NULL, "a write handle allocates the transfer buffer");
    expect(mcp_bulk_rx(MCP_BULK_CHUNK + 1, &rc) == NULL && rc == PTP_RC_ERROR, "oversized writes are refused");
    mcp_handle_release(h);
    mcp_worker_housekeeping();
    for (i = 0; i < 2100; i++) plat_now_ms();
    mcp_worker_housekeeping();
    expect(mcp_bulk_rx(16, &rc) == NULL, "an idle file read handle does not pin the transfer buffer");
    mcp_handle_release(rd);
    mcp_worker_housekeeping();
    expect(mcp_bulk_rx(16, &rc) == NULL, "the transfer buffer is freed when no handle can use it");
    {
        uint8_t hello[2048];
        char want[32];
        uint32_t out_len = 0;
        snprintf(want, sizeof(want), "\"slots\":%d,", MCP_SLOTS);
        mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello) - 1, &out_len, &rc);
        hello[out_len < sizeof(hello) ? out_len : sizeof(hello) - 1] = 0;
        expect(strstr((const char *)hello + MCP_FRAME_HEADER, want) != NULL, "HELLO advertises the real slot count");
    }
}

static void test_read_pressure(void)
{
    int i;
    char json[2048];
    uint8_t out[16];
    uint32_t rc, n, first = 0, last = 0, second = 0;
    mcp_handle *ram, *upload;
    mcp_reset();
    plat_host_reset_fs();
    {
        uint8_t hello[1024];
        expect(mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &n, &rc) == 0,
               "read pressure lease");
    }
    ram = mcp_handle_alloc(1);
    upload = mcp_handle_alloc(2);
    expect(ram && upload, "reserve non-file handles");
    if (!ram || !upload) return;
    ram->ram_id = 123;
    for (i = 0; i < 3 * MCP_HANDLES; i++) {
        const char *p;
        rpc("{\"jsonrpc\":\"2.0\",\"id\":970,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_read\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/README.TXT\",\"length\":1}}}", json, sizeof(json));
        p = strstr(json, "\"bulk_handle\":");
        expect(p != NULL, "inline reads can outlive the handle table");
        if (!p) break;
        last = (uint32_t)atoi(p + 14);
        if (!i) {
            first = last;
            expect(mcp_wire(MCP_SUB_BULK_READ, first, 0, 0, 1, NULL, 0, out, sizeof(out), &n, &rc) == 0,
                   "start a partial file download");
        }
        if (i == 1) second = last;
    }
    expect(mcp_handle_find_id(first) && mcp_handle_find_id(last), "protect partial and newest reads");
    expect(ram->ram_id == 123 && upload->kind == 2, "never evict RAM or uploads");
    expect(second && !mcp_handle_find_id(second), "evicted handle id stays stale");
    mcp_host_defer_bulk = 1;
    expect(mcp_wire(MCP_SUB_BULK_READ, last, 0, 0, 1, NULL, 0, out, sizeof(out), &n, &rc) < 0 &&
           rc == PTP_RC_BUSY, "queue a read before applying pressure");
    for (i = 0; i < MCP_HANDLES; i++) {
        mcp_handle *h = &mcp_handles[i];
        if (h->kind == 1 && !h->ram_id && h->id != last) h->read_active = 1;
    }
    expect(!mcp_handle_alloc(4), "queued and active downloads cannot be displaced");
    mcp_worker_housekeeping();
    expect(!mcp_handle_alloc(4), "an unfetched reply remains pinned");
    if (mcp_handle_find_id(first)) mcp_handle_find_id(first)->read_ms -= 60001u;
    expect(mcp_handle_alloc(4) && !mcp_handle_find_id(first), "abandoned partial download yields a slot");
    expect(mcp_wire(MCP_SUB_BULK_READ, last, 0, 0, 1, NULL, 0, out, sizeof(out), &n, &rc) == 0 &&
           n == 1, "the pinned reply is still delivered");
    mcp_host_defer_bulk = 0;
    expect(!mcp_handle_alloc(4), "a delivered partial chunk keeps the read active");
    if (mcp_handle_find_id(last)) {
        uint32_t size = mcp_handle_find_id(last)->size;
        expect(size && mcp_wire(MCP_SUB_BULK_READ, last, size - 1, 0, 1, NULL, 0,
                                out, sizeof(out), &n, &rc) == 0, "deliver the last byte");
        expect(mcp_handle_alloc(4) && !mcp_handle_find_id(last), "EOF permits reuse under pressure");
    }
    mcp_reset();
}

static void test_bulk_queued(void)
{
    static uint8_t data[MCP_BULK_CHUNK];
    uint8_t out[16], back[64];
    const uint8_t *reply = NULL;
    mcp_handle *w, *r;
    uint8_t *in;
    uint32_t rc = 0, out_len = 0, got = 0;
    int i;
    for (i = 0; i < (int)sizeof(data); i++) data[i] = (uint8_t)(i * 7);
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    plat_fs_mkdir("B:/MCPSTG");
    plat_fs_write_all("B:/MCPSTG/QW", (const uint8_t *)"", 0);
    mcp_host_defer_bulk = 1;
    mcp_bulk_reset();
    expect(mcp_worker_delay_ms() == 20, "idle worker retains normal cadence");
    w = mcp_handle_alloc(2);
    expect(w != NULL, "queued write handle");
    if (!w) goto done;
    strncpy(w->stage_path, "B:/MCPSTG/QW", sizeof(w->stage_path) - 1);
    strncpy(w->mode, "create", sizeof(w->mode) - 1);
    w->size = 64;
    in = mcp_bulk_rx(32, &rc);
    expect(in != NULL, "write data lands in the transfer buffer");
    if (!in) goto done;
    memcpy(in, data, 32);
    expect(mcp_wire(MCP_SUB_BULK_WRITE, w->id, 0, 0, 32, in, 32, out, sizeof(out), &out_len, &rc) < 0 && rc == PTP_RC_BUSY,
           "a staged write is queued for the worker");
    expect(mcp_worker_delay_ms() == 2, "queued work shortens the next wait");
    expect(mcp_bulk_rx(32, &rc) == NULL && rc == PTP_RC_BUSY, "a retry while queued is drained and answered BUSY");
    mcp_worker_housekeeping();
    in = mcp_bulk_rx(32, &rc);
    expect(in != NULL, "the transfer buffer is free once the worker wrote the chunk");
    if (!in) goto done;
    memcpy(in, data, 32);
    expect(mcp_wire(MCP_SUB_BULK_WRITE, w->id, 0, 0, 32, in, 32, out, sizeof(out), &out_len, &rc) == 0,
           "the retried chunk completes");
    expect(mcp_worker_delay_ms() == 2, "write completion keeps the burst active");
    for (i = 0; i < 101; i++) plat_now_ms();
    expect(mcp_worker_delay_ms() == 20, "a stalled host cannot leave the worker polling rapidly");
    expect(w->received == 32 && plat_fs_read("B:/MCPSTG/QW", 0, back, 32, &got) == 0 && got == 32 &&
           memcmp(back, data, 32) == 0, "the worker wrote the received bytes");

    plat_fs_write_all("B:/MCPSTG/QR", data, sizeof(data));
    r = mcp_handle_alloc(1);
    expect(r != NULL, "queued read handle");
    if (!r) goto done;
    strncpy(r->path, "B:/MCPSTG/QR", sizeof(r->path) - 1);
    r->size = sizeof(data);
    expect(mcp_wire_ex(MCP_SUB_BULK_READ, r->id, 0, 0, MCP_BULK_CHUNK, NULL, 0, out, sizeof(out), &out_len, &reply, &rc) < 0 &&
           rc == PTP_RC_BUSY, "a file read is queued for the worker");
    mcp_worker_housekeeping();
    expect(mcp_wire_ex(MCP_SUB_BULK_READ, r->id, 0, 0, MCP_BULK_CHUNK, NULL, 0, out, sizeof(out), &out_len, &reply, &rc) == 0 &&
           out_len == MCP_BULK_CHUNK && reply && memcmp(reply, data, MCP_BULK_CHUNK) == 0,
           "the read is served from the transfer buffer");
    expect(mcp_worker_delay_ms() == 2, "read completion keeps the burst active");
    mcp_bulk_reset();
    expect(mcp_worker_delay_ms() == 20, "reset ends rapid polling");
    expect(mcp_wire_ex(MCP_SUB_BULK_READ, r->id, 0, 0, 16, NULL, 0, out, sizeof(out), &out_len, &reply, &rc) < 0 &&
           rc == PTP_RC_BUSY, "a second read is queued");
    mcp_worker_housekeeping();
    expect(mcp_bulk_rx(16, &rc) != NULL, "incoming write data may replace an unfetched read");
    expect(mcp_wire_ex(MCP_SUB_BULK_READ, r->id, 0, 0, 16, NULL, 0, out, sizeof(out), &out_len, &reply, &rc) < 0 &&
           rc == PTP_RC_BUSY, "the replaced read is queued again instead of returning stale bytes");
    mcp_worker_housekeeping();
    expect(mcp_wire_ex(MCP_SUB_BULK_READ, r->id, 0, 0, 16, NULL, 0, out, sizeof(out), &out_len, &reply, &rc) == 0 &&
           out_len == 16 && reply && memcmp(reply, data, 16) == 0, "the requeued read returns the file bytes");
    mcp_handle_release(r);
    mcp_handle_release(w);
    mcp_worker_housekeeping();
    expect(mcp_bulk_rx(16, &rc) == NULL, "queued transfers leave no buffer behind");
done:
    mcp_host_defer_bulk = 0;
    for (i = 0; i < MCP_HANDLES; i++) if (mcp_handles[i].used) mcp_handle_release(&mcp_handles[i]);
    if (plat_fs_exists("B:/MCPSTG/QW")) plat_fs_remove("B:/MCPSTG/QW");
    if (plat_fs_exists("B:/MCPSTG/QR")) plat_fs_remove("B:/MCPSTG/QR");
}

/* Batch rollback must undo changes newest first: a key changed twice ends at
 * its value from before the batch. */
static void test_svcrev_batch_rollback_order(void)
{
    char json[4096];
    char iso[16];
    int tick, value = -1;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    expect(plat_setting_set("iso", "160") == 0, "svcrev: iso starts at 160");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9101,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"rollback_on_failure\",\"changes\":[{\"key\":\"iso\",\"value\":\"200\"},{\"key\":\"iso\",\"value\":\"400\"},{\"key\":\"iso\",\"value\":\"7\"}]},\"_mcp\":{\"op_id\":\"svcrev-rb1\"}}}", json, sizeof(json));
    expect(strstr(json, "\"rolled_back\":true") != NULL, "svcrev: a repeated-key batch reports its rollback");
    iso[0] = 0;
    plat_setting_get("iso", iso, sizeof(iso));
    expect(strcmp(iso, "160") == 0, "svcrev: rollback restores the value from before the batch, not an intermediate one");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    expect(plat_ml_setting_set("module.console", 0) == 0, "svcrev: module.console starts at 0");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9102,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_set_many\",\"arguments\":{\"changes\":[{\"key\":\"module.console\",\"value\":1},{\"key\":\"module.console\",\"value\":0},{\"key\":\"no.such\",\"value\":1}]},\"_mcp\":{\"op_id\":\"svcrev-rb2\"}}}", json, sizeof(json));
    expect(strstr(json, "\"rolled_back\":true") != NULL, "svcrev: a repeated-key ML batch reports its rollback");
    expect(plat_ml_setting_get("module.console", &value) == 0 && value == 0,
           "svcrev: ML rollback restores the value from before the batch");
}

/* A full 16-change batch must report what it applied, not fail after the
 * writes because its outcome list outgrew a stack buffer. */
static void test_svcrev_batch_full_report(void)
{
    static char req[4096];
    static char json[8192];
    int n, k, tick, kelvin_hits = 0;
    const char *p;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    n = snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":9111,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"best_effort\",\"changes\":[");
    for (k = 0; k < 16; k++)
        n += snprintf(req + n, sizeof(req) - (size_t)n, "%s{\"key\":\"wb_kelvin\",\"value\":\"%d\"}", k ? "," : "", 5000 + k * 10);
    snprintf(req + n, sizeof(req) - (size_t)n, "]},\"_mcp\":{\"op_id\":\"svcrev-full1\"}}}");
    rpc(req, json, sizeof(json));
    expect(strstr(json, "INTERNAL") == NULL, "svcrev: a full batch does not fail after applying its changes");
    for (p = json; (p = strstr(p, "\"status\":\"applied\"")) != NULL; p++) kelvin_hits++;
    expect(kelvin_hits == 16, "svcrev: a full batch reports all 16 applied changes");
    {
        char kv[16];
        kv[0] = 0;
        plat_setting_get("wb_kelvin", kv, sizeof(kv));
        expect(strcmp(kv, "5150") == 0, "svcrev: the last change of a full batch is in effect");
    }
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    n = snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":9112,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"best_effort\",\"changes\":[");
    for (k = 0; k < 15; k++)
        n += snprintf(req + n, sizeof(req) - (size_t)n, "{\"key\":\"wb_kelvin\",\"value\":\"%d\"},", 5200 + k * 10);
    snprintf(req + n, sizeof(req) - (size_t)n, "{\"key\":\"iso\",\"value\":\"7\"}]},\"_mcp\":{\"op_id\":\"svcrev-full2\"}}}");
    rpc(req, json, sizeof(json));
    expect(strstr(json, "PARTIAL") != NULL, "svcrev: a long batch with a refused change is partial");
    expect(strstr(json, "\"failed_key\":\"iso\"") != NULL, "svcrev: a long failed batch still names the failed key");
}

static void test_svcrev_ml_batch_full_report(void)
{
    static char req[4096];
    static char json[8192];
    int n, k, tick, hits = 0, value = -1;
    const char *p;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    n = snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":9121,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_set_many\",\"arguments\":{\"changes\":[");
    for (k = 0; k < 16; k++)
        n += snprintf(req + n, sizeof(req) - (size_t)n, "%s{\"key\":\"module.console\",\"value\":%d}", k ? "," : "", k & 1);
    snprintf(req + n, sizeof(req) - (size_t)n, "]},\"_mcp\":{\"op_id\":\"svcrev-mlfull\"}}}");
    rpc(req, json, sizeof(json));
    expect(strstr(json, "INTERNAL") == NULL, "svcrev: a full ML batch does not fail after applying its changes");
    for (p = json; (p = strstr(p, "\"status\":\"applied\"")) != NULL; p++) hits++;
    expect(hits == 16, "svcrev: a full ML batch reports all 16 applied changes");
    expect(plat_ml_setting_get("module.console", &value) == 0 && value == 1, "svcrev: the last ML change is in effect");
}

/* A recording that starts after the start poll gave up must stay stoppable. */
static void test_svcrev_video_late_start(void)
{
    char json[2048];
    int tick;
    plat_video_stop();
    mcp_recording_owned = 0;
    mcp_video_stop_unknown = 0;
    mcp_video_pending_clip[0] = 0;
    mcp_video_max_s = 0;
    plat_set_profile(4);
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    mcp_host_failpoint = 37;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9131,\"method\":\"tools/call\",\"params\":{\"name\":\"video_start\",\"arguments\":{\"backend\":\"canon\",\"max_duration_s\":5},\"_mcp\":{\"op_id\":\"svcrev-late1\"}}}", json, sizeof(json));
    mcp_host_failpoint = 0;
    expect(strstr(json, "OUTCOME_UNKNOWN") != NULL, "svcrev: a late recording start is outcome-unknown");
    expect(plat_is_recording(), "svcrev: the late start left the camera recording");
    expect(mcp_recording_owned == 1, "svcrev: a late recording start is owned so it can be stopped");
    expect(mcp_video_max_s == 5, "svcrev: a late recording start keeps its duration limit");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9132,\"method\":\"tools/call\",\"params\":{\"name\":\"video_status\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"elapsed_ms\":null") == NULL, "svcrev: a late recording reports elapsed time");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9133,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"svcrev-late2\"}}}", json, sizeof(json));
    expect(strstr(json, "\"finalized\":true") != NULL, "svcrev: video_stop finalizes a late recording");
    expect(!plat_is_recording(), "svcrev: video_stop ends a late recording");
    plat_video_stop();
    mcp_recording_owned = 0;
    mcp_video_max_s = 0;
}

static void pending_start(char *json, const char *op)
{
    char req[384];
    int i;
    plat_set_profile(4);
    for (i = 0; i < 1001; i++) plat_now_ms();
    mcp_host_failpoint = 38;
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":9145,\"method\":\"tools/call\","
             "\"params\":{\"name\":\"video_start\",\"arguments\":{\"backend\":\"canon\","
             "\"max_duration_s\":5},\"_mcp\":{\"op_id\":\"%s\"}}}", op);
    rpc(req, json, 2048);
    mcp_host_failpoint = 0;
    expect(strstr(json, "OUTCOME_UNKNOWN") && strstr(json, "\"retryable\":false"),
           "a queued start is uncertain and must not be retried");
    expect(!plat_is_recording() && !mcp_recording_owned && mcp_video_max_s == 5,
           "preserve the limit without claiming an idle camera");
}

static void test_movie_button_policy(void)
{
    char json[2048];
    int tick;
    expect(movie_start_block(0, 1, 0, 0, 0, 0) != 0, "photo Live View is not a movie start");
    expect(movie_start_block(1, 0, 0, 0, 0, 0) != 0, "movie mode without Live View is refused");
    expect(movie_start_block(1, 1, 1, 0, 0, 0) != 0, "paused Live View is refused");
    expect(movie_start_block(1, 1, 0, 1, 0, 0) != 0, "an open menu is refused");
    expect(movie_start_block(1, 1, 0, 0, 1, 0) != 0, "a held half-shutter is refused");
    expect(movie_start_block(1, 1, 0, 0, 0, 1) != 0, "a Canon UI lock is refused");
    expect(movie_start_block(1, 1, 0, 0, 0, 0) == 0, "movie Live View may post the record button");
    expect(movie_stop_action(0, 5000, 0, 0) == MOVIE_STOP_DONE, "an idle stop does not post");
    expect(movie_stop_action(1, 500, 0, 0) == MOVIE_STOP_WAIT, "stop waits for Canon's one second minimum");
    expect(movie_stop_action(1, 1100, 0, 0) == MOVIE_STOP_POST, "stop posts once the minimum has elapsed");
    expect(movie_stop_action(1, 5000, 1, 1000) == MOVIE_STOP_WAIT, "a posted stop is not repeated immediately");
    expect(movie_stop_action(1, 5000, 1, 2500) == MOVIE_STOP_POST, "one retry if the stop press is still recording");
    expect(movie_stop_action(1, 9000, 2, 5000) == MOVIE_STOP_WAIT, "no third record press");
    expect(movie_start_result(1, 100) == 0, "recording confirms the start");
    expect(movie_start_result(0, 100) == 1, "a fresh press stays pending");
    expect(movie_start_result(0, 8000) == -1, "a start that never records fails");
    plat_set_profile(4);
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    mcp_host_failpoint = 39;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9160,\"method\":\"tools/call\",\"params\":{\"name\":\"video_start\",\"arguments\":{\"backend\":\"canon\",\"max_duration_s\":5},\"_mcp\":{\"op_id\":\"movie-lv\"}}}", json, sizeof(json));
    expect(strstr(json, "NOT_AVAILABLE_IN_STATE") != 0, "video_start refuses when movie Live View is blocked");
    expect(strstr(json, "movie Live View is not active") != 0, "the refusal names movie Live View");
    expect(!plat_is_recording() && !mcp_recording_owned, "a refused start does not record");
}

extern int plat_host_raw_on, plat_host_start_as, plat_host_saving;

static void video_call(char *json, int cap, int id, const char *tool, const char *args)
{
    char req[512];
    int i;
    for (i = 0; i < 1001; i++) plat_now_ms();
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\","
             "\"arguments\":%s,\"_mcp\":{\"op_id\":\"rec-%d\"}}}", id, tool, args, id);
    rpc(req, json, cap);
}

static void test_video_recorders(void)
{
    static const char canon[] = "{\"backend\":\"canon\"}", raw[] = "{\"backend\":\"ml_raw\"}", rec[] = "{\"recording_id\":\"rec-1\"}";
    char json[2048], name[16];
    expect(movie_backend_block(MOVIE_REC_CANON, 1, 0, 1, 0) == 0 && movie_backend_block(MOVIE_REC_CANON, 1, 0, 1, 1) == 0,
           "4K 25p records Canon's movie with ML RAW beside it");
    expect(movie_backend_block(MOVIE_REC_CANON, 1, 0, 0, 0) != 0 && movie_backend_block(MOVIE_REC_RAW, 1, 0, 1, 0) != 0,
           "other sizes stay blocked and 4K has no RAW-only backend");
    expect(movie_backend_block(MOVIE_REC_CANON, 0, 0, 0, 0) == 0 && movie_backend_block(MOVIE_REC_CANON, 1, 1, 0, 0) != 0,
           "Canon needs the ML RAW switch off");
    expect(movie_backend_block(MOVIE_REC_RAW, 1, 1, 0, 0) == 0 && movie_backend_block(MOVIE_REC_RAW, 0, 1, 0, 0) != 0,
           "ML RAW needs its switch on");
    expect(movie_backend_block(MOVIE_REC_RAW, 1, 0, 0, 0) != 0 && movie_backend_block(MOVIE_REC_RAW, 1, 1, 0, 1) != 0,
           "ML RAW needs 1080p25 and the shooting card");
    expect(movie_raw_stop_action(1, 5000, 0, 0, 0) == MOVIE_STOP_POST, "ML RAW gets its first stop press");
    expect(movie_raw_stop_action(1, 9000, 1, 5000, 0) == MOVIE_STOP_WAIT, "no second press while ML RAW is saving");
    expect(movie_raw_stop_action(1, 9000, 1, 5000, 1) == MOVIE_STOP_POST, "one more press if ML RAW still records");
    expect(movie_raw_stop_action(1, 9000, 2, 5000, 1) == MOVIE_STOP_WAIT, "no third ML RAW press");
    expect(movie_raw_name(name, sizeof(name), 13 * 3600 + 30 * 60 + 58, 0) == 0 && !strcmp(name, "R133058.MLV"), "ML RAW clip name");
    expect(movie_raw_name(name, sizeof(name), 86400 + 5, 26) == 0 && !strcmp(name, "R000005Z.MLV"), "ML RAW name past midnight with a suffix");
    expect(movie_split_clip("/RAW4K/S013245.MLV") && !movie_split_clip("/RAW4K/S013245.M00") &&
           !movie_split_clip("/DCIM/100EOS5D/S013245.MLV") && !movie_split_clip("/RAW4K/S1") &&
           !movie_split_clip("/RAW4K/S013245.MLV.OLD"), "recognize only the two-card master on CF");
    expect(movie_raw_name(name, sizeof(name), 0, 27) < 0 && movie_raw_name(name, 12, 0, 0) < 0, "ML RAW name bounds");

    mcp_reset();
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    plat_host_raw_on = 1;
    video_call(json, sizeof(json), 9201, "video_start", canon);
    expect(strstr(json, "ML RAW video is on") && !plat_is_recording(), "canon is refused while ML RAW is on");
    video_call(json, sizeof(json), 9202, "video_start", raw);
    expect(strstr(json, "\"recorder\":\"ml_raw\"") && plat_is_recording(), "ML RAW starts and is named");
    video_call(json, sizeof(json), 9203, "video_status", rec);
    expect(strstr(json, "\"recorder\":\"ml_raw\"") != NULL, "status names the running recorder");
    plat_host_saving = 1;
    video_call(json, sizeof(json), 9204, "video_stop", rec);
    expect(strstr(json, "still saving") && mcp_recording_owned, "a saving ML RAW clip stays owned");
    plat_host_saving = 0;
    video_call(json, sizeof(json), 9205, "video_stop", rec);
    expect(strstr(json, "\"finalized\":true") && strstr(json, ".MLV"), "the saved clip is the MLV");
    plat_host_raw_on = 0;
    video_call(json, sizeof(json), 9206, "video_start", raw);
    expect(strstr(json, "ML RAW video is off") && !plat_is_recording(), "ml_raw is refused while the switch is off");

    plat_host_start_as = MOVIE_REC_RAW;
    video_call(json, sizeof(json), 9207, "video_start", canon);
    expect(strstr(json, "ML RAW started instead of Canon video; stopped, clip /DCIM/") && !plat_is_recording() &&
           !mcp_video_needs_finalize(), "the wrong recorder is stopped and reported");
    plat_host_saving = 1;
    video_call(json, sizeof(json), 9208, "video_start", canon);
    expect(strstr(json, "still recording") && mcp_recording_owned && mcp_video_max_s == 1, "a wrong recorder that keeps running stays owned");
    plat_host_saving = 0;
    plat_host_start_as = 0;
    video_call(json, sizeof(json), 9209, "video_stop", rec);
    expect(strstr(json, "\"finalized\":true") && !plat_is_recording(), "and can be stopped");

    video_call(json, sizeof(json), 9210, "video_start", canon);
    mcp_host_failpoint = 10;
    video_call(json, sizeof(json), 9211, "video_stop", rec);
    mcp_host_failpoint = 0;
    expect(strstr(json, "OUTCOME_UNKNOWN") && mcp_video_stop_unknown, "an unnamed clip is unknown first");
    mcp_lease_finalize_only = 1;
    video_call(json, sizeof(json), 9212, "fs_list", "{\"volume\":\"sd\",\"path\":\"/DCIM\"}");
    expect(strstr(json, "only video_stop") == NULL && strstr(json, "\"ok\":true"), "the card can be read to find the clip");
    video_call(json, sizeof(json), 9213, "video_stop", rec);
    expect(strstr(json, "\"finalized\":false") && !mcp_video_needs_finalize() && !mcp_lease_finalize_only,
           "asking again releases the camera");
    mcp_reset();
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
}

static void test_video_start_after_rpc(void)
{
    char json[2048];
    int i;
    pending_start(json, "queued-start-1");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9146,\"method\":\"tools/call\",\"params\":{\"name\":\"video_status\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"start_pending\":true") != NULL, "status exposes the outstanding request");
    for (i = 0; i < 1001; i++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9147,\"method\":\"tools/call\",\"params\":{\"name\":\"video_start\",\"arguments\":{\"backend\":\"canon\"},\"_mcp\":{\"op_id\":\"queued-retry\"}}}", json, sizeof(json));
    expect(strstr(json, "NOT_AVAILABLE_IN_STATE") && !plat_is_recording(), "do not dispatch a second start");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9148,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"queued-stop\"}}}", json, sizeof(json));
    expect(strstr(json, "OUTCOME_UNKNOWN") != NULL, "stop cannot report success before dispatch");
    plat_host_complete_start(1);
    mcp_worker_housekeeping();
    expect(mcp_recording_owned && plat_is_recording() && mcp_video_max_s == 5,
           "the worker owns a start first observed after the RPC");
    for (i = 0; i < 1001; i++) plat_now_ms();
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9149,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"queued-finalize\"}}}", json, sizeof(json));
    expect(strstr(json, "\"finalized\":true") && !plat_is_recording(), "stop finalizes the delayed start");

    pending_start(json, "queued-start-2");
    {
        uint8_t hello[256];
        uint32_t len = 0, rc = 0;
        mcp_wire(MCP_SUB_GOODBYE, 0, 0, 0, 0, NULL, 0, hello, sizeof(hello), &len, &rc);
        expect(mcp_lease_finalize_only && mcp_video_start_pending, "GOODBYE retains the unresolved start");
        mcp_wire(MCP_SUB_HELLO, 1, 0, 0, 0, NULL, 0, hello, sizeof(hello), &len, &rc);
        expect(mcp_lease_finalize_only && mcp_video_start_pending, "HELLO preserves pending ownership");
    }
    mcp_worker_housekeeping();
    expect(mcp_lease_finalize_only && mcp_video_max_s == 5, "pending start keeps finalize-only alive");
    for (i = 0; i < 5001; i++) plat_now_ms();
    plat_host_complete_start(1);
    mcp_worker_housekeeping();
    expect(!plat_is_recording() && mcp_video_pending_clip[0] == '/',
           "a start past its original deadline is stopped without another host call");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9150,\"method\":\"tools/call\",\"params\":{\"name\":\"video_stop\",\"arguments\":{\"recording_id\":\"rec-1\"},\"_mcp\":{\"op_id\":\"queued-reap\"}}}", json, sizeof(json));
    expect(strstr(json, "\"finalized\":true") && !mcp_lease_finalize_only, "late clip releases the expired lease");

    mcp_reset();
    pending_start(json, "queued-start-3");
    mcp_lease_active = 1;
    mcp_lease_last_ms = plat_now_ms() - 60001;
    mcp_worker_housekeeping();
    expect(mcp_lease_finalize_only && mcp_video_max_s == 5, "expiry retains the pending start");
    plat_host_complete_start(0);
    mcp_worker_housekeeping();
    expect(!mcp_recording_owned && !mcp_video_max_s && !mcp_video_start_pending &&
           !mcp_lease_finalize_only, "terminal refusal clears the outstanding start and expired lease");
    plat_video_start();
    for (i = 0; i < 5001; i++) plat_now_ms();
    mcp_worker_housekeeping();
    expect(plat_is_recording() && !mcp_recording_owned, "a later manual recording remains untouched");
    plat_video_stop();
}

/* A bracket offset that would push exposure compensation past 32 bits is
 * refused before any setting changes or the shutter fires. */
static void test_svcrev_bracket_offset_range(void)
{
    char json[2048];
    char now[16];
    int tick, before = -1, after = -1;
    plat_set_profile(4);
    plat_setting_set("exposure_compensation", "4");
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    plat_shutter_count(&before);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9141,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_bracket\",\"arguments\":{\"ev_offsets\":[1,2147483647],\"restore\":true},\"_mcp\":{\"op_id\":\"svcrev-brk1\"}}}", json, sizeof(json));
    plat_shutter_count(&after);
    expect(strstr(json, "OUT_OF_RANGE") != NULL && strstr(json, "not_applied") != NULL,
           "svcrev: an offset past the 32-bit exposure range is refused up front");
    expect(before == after, "svcrev: a refused bracket does not release the shutter");
    now[0] = 0;
    plat_setting_get("exposure_compensation", now, sizeof(now));
    expect(strcmp(now, "4") == 0, "svcrev: a refused bracket leaves exposure compensation unchanged");
    expect(mcp_capture_busy == 0, "svcrev: a refused bracket leaves no capture lock");
}

/* Appending to a file near 4 GiB must not wrap the size check and start
 * copying the whole file into staging. */
static void test_svcrev_append_size_wrap(void)
{
    char json[2048], req[1024], args[512], etag[64], upid[48], grant[96];
    const char *idp;
    mcp_handle *upload;
    int n = 0, tick;
    plat_set_profile(4);
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    expect(plat_fs_write_all("B:/DCIM/BIGCLIP.MOV", (const uint8_t *)"0123456789abcdef", 16) == 0, "svcrev: big clip seed");
    plat_host_set_size("B:/DCIM/BIGCLIP.MOV", 0xFFFFFF00u);
    /* The simulator derives free space from file sizes; keep the card roomy. */
    plat_test_set_free((uint64_t)1 << 40);
    expect(grab_etag("/DCIM/BIGCLIP.MOV", etag, sizeof(etag)) == 0, "svcrev: big clip etag");
    snprintf(args, sizeof(args), "{\"volume\":\"sd\",\"path\":\"/DCIM/BIGCLIP.MOV\",\"mode\":\"append\",\"size\":\"512\",\"expected_etag\":\"%s\"}", etag);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":9151,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"svcrev-apw1\"}}}", args);
    rpc(req, json, sizeof(json));
    idp = strstr(json, "up-");
    expect(idp != NULL, "svcrev: append to a big clip begins");
    if (!idp) goto out;
    while (idp[n] && idp[n] != '"' && idp[n] != '\\' && n + 1 < (int)sizeof(upid)) {
        upid[n] = idp[n];
        n++;
    }
    upid[n] = 0;
    upload = mcp_handle_find_str(upid);
    expect(upload != NULL, "svcrev: append upload handle is open");
    if (!upload) goto out;
    {
        static uint8_t tail[512];
        memset(tail, 'T', sizeof(tail));
        plat_fs_write_all(upload->stage_path, tail, sizeof(tail));
        upload->received = sizeof(tail);
    }
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    snprintf(args, sizeof(args), "{\"upload_id\":\"%s\"}", upid);
    make_grant("svcrev-apw2", "fs_write_commit", args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":9152,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_write_commit\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"svcrev-apw2\",\"grant\":\"%s\"}}}", args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "QUOTA_EXCEEDED") != NULL && strstr(json, "append result too large") != NULL,
           "svcrev: append to a file near 4 GiB is refused by the size check, not by a failed copy");
    upload = mcp_handle_find_str(upid);
    if (upload) mcp_handle_release(upload);
out:
    plat_test_set_free(~(uint64_t)0);
    if (plat_fs_exists("B:/DCIM/BIGCLIP.MOV")) plat_fs_remove("B:/DCIM/BIGCLIP.MOV");
}

static void rpc_tool(char *json, int cap, const char *name, const char *args, const char *mcp)
{
    char req[1536];
    int n;
    if (mcp)
        n = snprintf(req, sizeof(req),
                     "{\"jsonrpc\":\"2.0\",\"id\":70,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":%s,\"_mcp\":%s}}",
                     name, args, mcp);
    else
        n = snprintf(req, sizeof(req),
                     "{\"jsonrpc\":\"2.0\",\"id\":70,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":%s}}",
                     name, args);
    expect(n > 0 && n < (int)sizeof(req), "tool request fits");
    rpc(req, json, cap);
}

static void test_shoot_pool(void)
{
    char json[8192];
    char needle[80];
    int tick;

    /* The dispatcher allows 40 calls per 1000 ms of plat_now_ms. */
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    plat_test_set_shoot_pool(0, 12345678u, 0x3010000);
    rpc_tool(json, sizeof(json), "ram_info", "{}", NULL);
    expect(strstr(json, "\"budget\":") != NULL && strstr(json, "\"free_heap\":") != NULL, "ram_info keeps budget and free_heap");
    expect(strstr(json, "\"regions\":\"allowlist-only\"") != NULL, "ram_info keeps regions");
    expect(strstr(json, "\"shoot_pool_free\":12345678") != NULL, "shoot pool normal free bytes");
    expect(strstr(json, "\"shoot_pool_reason\":null") != NULL, "shoot pool normal reason is null");
    snprintf(needle, sizeof(needle), "\"picture_quality\":%d", 0x3010000);
    expect(strstr(json, needle) != NULL, "picture_quality is the raw value");

    plat_test_set_shoot_pool(0, 0, 0x3010000);
    rpc_tool(json, sizeof(json), "ram_info", "{}", NULL);
    expect(strstr(json, "\"shoot_pool_free\":0") != NULL && strstr(json, "\"shoot_pool_reason\":null") != NULL,
           "a real empty pool is 0 with a null reason");

    plat_set_profile(0);
    plat_set_writes_unlocked(0);
    rpc_tool(json, sizeof(json), "ram_info", "{}", NULL);
    expect(strstr(json, "\"shoot_pool_free\":0") != NULL, "a locked read-only client can read the pool");
    plat_set_writes_unlocked(1);
    plat_set_profile(4);

    plat_test_set_shoot_pool(1, 0, 0x4060000);
    rpc_tool(json, sizeof(json), "ram_info", "{}", NULL);
    expect(strstr(json, "\"shoot_pool_free\":null") != NULL, "busy pool is null");
    expect(strstr(json, "\"shoot_pool_free\":0") == NULL, "busy pool is not reported as 0");
    expect(strstr(json, "\"shoot_pool_reason\":\"busy\"") != NULL, "busy pool reason");
    snprintf(needle, sizeof(needle), "\"picture_quality\":%d", 0x4060000);
    expect(strstr(json, needle) != NULL, "picture_quality is still a number when the pool is busy");

    plat_test_set_shoot_pool(2, 99u, 7);
    rpc_tool(json, sizeof(json), "ram_info", "{}", NULL);
    expect(strstr(json, "\"shoot_pool_free\":null") != NULL && strstr(json, "\"shoot_pool_free\":0") == NULL,
           "invalid pool is null");
    expect(strstr(json, "\"shoot_pool_reason\":\"invalid\"") != NULL, "invalid pool reason");
    expect(strstr(json, "\"picture_quality\":7,") != NULL, "picture_quality is still a number when the pool is invalid");

    plat_test_set_shoot_pool(3, 1u, 0x3010000);
    rpc_tool(json, sizeof(json), "ram_info", "{}", NULL);
    expect(strstr(json, "\"shoot_pool_free\":null") != NULL && strstr(json, "\"shoot_pool_reason\":\"unsupported model\"") != NULL,
           "unsupported model hides the pool");
    rpc_tool(json, sizeof(json), "ram_regions", "{}", NULL);
    expect(strstr(json, "\"region_id\":\"ram-main\"") != NULL && strstr(json, "\"access\":\"read\"") != NULL, "main RAM is listed read only");
    host_ram[4] = 0xab; host_ram[255] = 0xcd;
    rpc_tool(json, sizeof(json), "ram_region_read", "{\"region_id\":\"ram-main\",\"offset\":16388,\"length\":2}", NULL);
    expect(strstr(json, "\"hex\":\"ab00\"") != NULL, "main RAM is read");
    rpc_tool(json, sizeof(json), "ram_region_read", "{\"region_id\":\"ram-main\",\"offset\":16639,\"length\":1}", NULL);
    expect(strstr(json, "\"hex\":\"cd\"") != NULL, "the last byte is read");
    static const char *const outside[] = {"16639,\"length\":2", "16383,\"length\":1", "16384,\"length\":0",
        "16384,\"length\":257", "4294967295,\"length\":2", "3221225472,\"length\":4"};
    for (unsigned k = 0; k < sizeof(outside) / sizeof(outside[0]); k++) {
        char args[96];
        snprintf(args, sizeof(args), "{\"region_id\":\"ram-main\",\"offset\":%s}", outside[k]);
        rpc_tool(json, sizeof(json), "ram_region_read", args, NULL);
        expect(strstr(json, "OUT_OF_RANGE") != NULL, outside[k]);
    }
    rpc_tool(json, sizeof(json), "ram_region_read", "{\"region_id\":\"reg-1-1\",\"offset\":16384,\"length\":4}", NULL);
    expect(strstr(json, "NOT_FOUND") != NULL, "an unknown region is refused");
    rpc_tool(json, sizeof(json), "diag_status", "{}", NULL);
    expect(strstr(json, "\"cpu_percent\":37") != NULL, "CPU load is reported");
    rpc_tool(json, sizeof(json), "canon_settings_list", "{\"group\":\"exposure\"}", NULL);
    expect(strstr(json, "\"min\":200,\"max\":2200") != NULL, "the lens range is reported with the aperture");

    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    plat_test_set_shoot_pool(0, 48u * 1024u * 1024u, 0x3010000);
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
}

int main(void)
{
    test_grant_provisioning();
    test_json();
    test_schema_prop_exact();
    test_schema_decode();
    test_dir_etag_walk();
    test_schema_pattern_and_item_len();
    test_path();
    test_hello_and_info();
    test_event_seq_cursor();
    test_fs_and_policy();
    test_ram();
    test_shoot_pool();
    test_ui();
    test_raw_standby();
    test_unavailable();
    test_review_fixes();
    test_observed();
    test_lens_and_style();
    test_clock();
    test_tasks();
    test_focus_queue();
    test_bracket_partial();
    test_capture_file();
    test_burst_partial();
    test_mode_get();
    test_display_state();
    test_video_status();
    test_lv_status();
    test_stream_timeout();
    test_lease_release_policy();
    test_lease_finalize_only();
    test_lease_end_reply();
    test_sensor_watch();
    test_update_digest();
    test_hello_leaves_journal_to_worker();
    test_update_journal_recovery();
    test_signed_packages();
    test_batch_rollback();
    test_ml_batch_rollback();
    test_no_space();
    test_journal_boundaries();
    test_delete_space();
    test_short_and_alloc();
    test_nonce_kept();
    test_replay_allocation_failure();
    test_handle_storage();
    test_journal_restore();
    test_wire_submit_fetch();
    test_slot_lease_memory();
    test_bulk_read_etag();
    test_wire_ram_budget();
    test_bulk_buffer();
    test_bulk_queued();
    test_movie_format();
    test_high_frame_rate();
    test_file_destination();
    test_movie_servo_af();
    test_image_quality();
    test_patch_ranges();
    test_module_guard();
    test_review12_adversarial();
    test_list_cursor_skips_long_name();
    test_review15_followup();
    test_review16_followup();
    test_review17_followup();
    test_oversize_minus2();
    test_soak_no_growth();
    test_weak_etag();
    test_every_tool_dispatches();
    test_svcrev_batch_rollback_order();
    test_svcrev_batch_full_report();
    test_svcrev_ml_batch_full_report();
    test_menu_list_and_rules();
    test_menu_and_afma();
    test_faults();
    test_svcrev_video_late_start();
    test_movie_button_policy();
    test_svcrev_bracket_offset_range();
    test_svcrev_append_size_wrap();
    test_video_recorders();
    test_video_start_after_rpc();
    test_read_pressure();
    mcp_shutdown();
    expect(plat_host_live_allocs() == 0, "unload frees every module allocation");
    if (fails) {
        fprintf(stderr, "%d failures\n", fails);
        return 1;
    }
    printf("ok\n");
    return 0;
}
