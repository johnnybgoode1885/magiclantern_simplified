#include "../mcp.h"
#include "../mcp_priv.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

extern void plat_host_reset_fs(void);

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

static void test_path(void)
{
    char out[128];
    mcp_err err;
    expect(mcp_path_normalize("sd", "/DCIM/README.TXT", out, sizeof(out), &err) == 0, "normalize ok");
    expect(mcp_path_normalize("sd", "/../etc", out, sizeof(out), &err) < 0, "traversal");
    expect(mcp_path_normalize("sd", "A:/DCIM", out, sizeof(out), &err) < 0, "drive prefix");
    expect(mcp_path_protected("/AUTOEXEC.BIN") == 1, "protected boot file");
    expect(mcp_path_protected("/MCPJRN") == 1 && mcp_path_protected("/MCPJRN/J1") == 1, "journal records are protected");
    /* A trailing slash must not hide a trailing dot or space (FAT drops them). */
    expect(mcp_path_normalize("sd", "/ML/MODULES./", out, sizeof(out), &err) < 0, "trailing dot behind slash");
    expect(mcp_path_normalize("sd", "/ML/MODULES /", out, sizeof(out), &err) < 0, "trailing space behind slash");
    expect(mcp_path_normalize("sd", "/AUTOEXEC.BIN./", out, sizeof(out), &err) < 0, "boot file alias behind slash");
    expect(mcp_path_normalize("sd", "/ML/MODULE?", out, sizeof(out), &err) < 0, "wildcard rejected");
    expect(mcp_path_normalize("sd", "/ML/MODULES*", out, sizeof(out), &err) < 0, "star rejected");
    expect(mcp_path_normalize("sd", "/dcim//100canon/", out, sizeof(out), &err) == 0 &&
           strcmp(out, "/DCIM/100CANON") == 0, "slashes collapse and case folds");
    expect(mcp_path_normalize("sd", "/", out, sizeof(out), &err) == 0 && strcmp(out, "/") == 0, "root stays root");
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
    rpc("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}", json, sizeof(json));
    expect(strstr(json, "\"result\"") != NULL, "ping");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\",\"params\":{}}", json, sizeof(json));
    expect(strstr(json, "camera_info") != NULL, "tools/list camera_info");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":21,\"method\":\"tools/list\",\"params\":{\"cursor\":\"999999999999\"}}", json, sizeof(json));
    expect(strstr(json, "cursor is too large") != NULL, "a huge tools list cursor is rejected");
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
}

static void test_fs_and_policy(void)
{
    char json[8192];
    rpc("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_volumes\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "\"sd\"") != NULL, "fs_volumes");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_list\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM\"}}}", json, sizeof(json));
    expect(strstr(json, "README.TXT") != NULL, "fs_list");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_stat\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/DCIM/README.TXT\"}}}", json, sizeof(json));
    expect(strstr(json, "etag") != NULL, "fs_stat");
    plat_set_writes_unlocked(0);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/TMP\"},\"_mcp\":{\"op_id\":\"op1\"}}}", json, sizeof(json));
    expect(strstr(json, "PERMISSION_DENIED") != NULL, "writes locked");
    plat_set_writes_unlocked(1);
    plat_set_profile(4);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/TMP\"},\"_mcp\":{\"op_id\":\"op2\"}}}", json, sizeof(json));
    expect(strstr(json, "created") != NULL || strstr(json, "TMP") != NULL, "fs_mkdir");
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
    hmac_sha256(plat_session_key(), 32, (const uint8_t *)msg, (uint32_t)o.len, mac);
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
    rpc("{\"jsonrpc\":\"2.0\",\"id\":14,\"method\":\"tools/call\",\"params\":{\"name\":\"camera_capabilities\",\"arguments\":{\"cursor\":\"111\",\"limit\":4}}}", json, sizeof(json));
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
    expect(strstr(json, "UNSUPPORTED") != NULL, "picture style contrast is not written from the cache");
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
    rpc("{\"jsonrpc\":\"2.0\",\"id\":427,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set\",\"arguments\":{\"key\":\"image_quality\",\"value\":\"raw\"},\"_mcp\":{\"op_id\":\"iq1\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL, "image quality is not written");
}

static void test_no_space(void)
{
    char json[1024];
    int tick;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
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
    expect(strstr(json, "setting key does not fit") != NULL, "a too-long ML setting key is rejected");
    expect(plat_ml_setting_get("module.console", &value) == 0 && value == 1, "a too-long ML key does not leave the earlier change");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":443,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_settings_get\",\"arguments\":{\"keys\":[\"module.console.with.a.name.that.exceeds.the.buffer\"]}}}", json, sizeof(json));
    expect(strstr(json, "setting key does not fit") != NULL && strstr(json, "\"value\"") == NULL, "a too-long ML get key is not looked up");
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
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":437,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_set_many\",\"arguments\":{\"policy\":\"rollback_on_failure\",\"changes\":[{\"key\":\"iso\",\"value\":\"250\"},{\"key\":\"this-key-is-longer-than-the-setting-name-buffer\",\"value\":\"1\"}]},\"_mcp\":{\"op_id\":\"batch3\"}}}", json, sizeof(json));
    expect(strstr(json, "setting key does not fit") != NULL, "a too-long setting key is rejected");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":438,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"iso\"]}}}", json, sizeof(json));
    expect(strstr(json, "\"value\":\"180\"") != NULL, "a too-long setting key does not leave the earlier change");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":439,\"method\":\"tools/call\",\"params\":{\"name\":\"canon_settings_get\",\"arguments\":{\"keys\":[\"this-key-is-longer-than-the-setting-name-buffer\"]}}}", json, sizeof(json));
    expect(strstr(json, "setting key does not fit") != NULL && strstr(json, "\"value\"") == NULL, "a too-long get key is not looked up");
}

static void test_observed(void)
{
    char json[2048];
    rpc("{\"jsonrpc\":\"2.0\",\"id\":410,\"method\":\"tools/call\",\"params\":{\"name\":\"video_formats\",\"arguments\":{}}}", json, sizeof(json));
    expect(strstr(json, "full-hd") != NULL, "current movie mode label");
    expect(strstr(json, "\"fps\":25") != NULL, "current movie mode fps");
    expect(strstr(json, "only the current movie mode") != NULL, "movie catalog is not invented");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":411,\"method\":\"tools/call\",\"params\":{\"name\":\"video_formats\",\"arguments\":{\"backend\":\"ml_raw\"}}}", json, sizeof(json));
    expect(strstr(json, "formats\":[]") == NULL || strstr(json, "full-hd") != NULL, "fake ML RAW uses the observed canon mode");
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
        for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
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
    for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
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
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
    plat_fs_write_all("B:/DCIM/COPYSRC.BIN", (const uint8_t *)"COPY", 4);
    plat_shooting_free(&before);
    rpc("{\"jsonrpc\":\"2.0\",\"id\":519,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_copy\",\"arguments\":{\"src_volume\":\"sd\",\"src_path\":\"/DCIM/COPYSRC.BIN\",\"dst_volume\":\"sd\",\"dst_path\":\"/DCIM/COPYDST.BIN\"},\"_mcp\":{\"op_id\":\"cpy1\"}}}", json, sizeof(json));
    plat_shooting_free(&after);
    expect(strstr(json, "\"bytes\":\"4\"") != NULL, "copy reports the source size");
    expect(after + 4 == before, "copy reduces free space by the source size");
    expect(plat_fs_exists("B:/DCIM/COPYSRC.BIN") && plat_fs_exists("B:/DCIM/COPYDST.BIN"), "copy keeps the source and the destination");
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
        char cur[32];
        int n = 0;
        expect(cp != NULL, "a partial directory list returns a cursor");
        if (cp) {
            cp += 15;
            while (cp[n] && cp[n] != '"' && n + 1 < (int)sizeof(cur)) {
                cur[n] = cp[n];
                n++;
            }
            cur[n] = 0;
            expect(strchr(cur, ':') != NULL, "the directory cursor includes the media generation");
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
    for (i = 0; i < MCP_NONCE; i++) mcp_nonces[i].used = 0;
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
    /* Skip the etag I/O buffers (they fall back to a stack buffer) and the
     * truncate buffer, so the staged-replace verify buffer is the one to fail. */
    mcp_host_fail_skip = 3;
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
    expect(strstr(json, "\"queued\":3") != NULL, "focus steps are queued");
    expect(strstr(json, "\"completed\":null") != NULL, "queued focus steps are not reported as completed");
    expect(strstr(json, "lens movement was not confirmed") != NULL, "focus drive says movement was not confirmed");
    expect(strstr(json, "\"distance_before_cm\":150") != NULL, "focus drive reports the distance before the queue");
    expect(strstr(json, "\"distance_after_cm\":150") != NULL, "focus drive reports the distance after the queue");
    expect(strstr(json, "\"moved\":false") != NULL, "an unchanged focus distance is not movement");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":503,\"method\":\"tools/call\",\"params\":{\"name\":\"focus_drive\",\"arguments\":{\"direction\":\"far\",\"steps\":1,\"step_size\":2},\"_mcp\":{\"op_id\":\"foc2\"}}}", json, sizeof(json));
    expect(strstr(json, "UNSUPPORTED") != NULL, "an unapplied focus step size is rejected");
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
    rpc("{\"jsonrpc\":\"2.0\",\"id\":501,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_bracket\",\"arguments\":{\"ev_offsets\":[1,2],\"restore\":true},\"_mcp\":{\"op_id\":\"brkp\"}}}", json, sizeof(json));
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
        rpc("{\"jsonrpc\":\"2.0\",\"id\":512,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_bracket\",\"arguments\":{\"ev_offsets\":[1,2],\"restore\":true},\"_mcp\":{\"op_id\":\"brks\"}}}", json, sizeof(json));
        expect(strstr(json, "\"exposures_confirmed\":1") != NULL, "a bracket confirms only shutter advances");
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
        for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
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
            expect(shut1 == shut0 + 1, "the skipped shutter advance is not counted twice");
            expect(left1 == left0 - 1, "a skipped shutter does not reduce remaining shots");
            mcp_host_failpoint = 0;
        }
        rpc("{\"jsonrpc\":\"2.0\",\"id\":507,\"method\":\"tools/call\",\"params\":{\"name\":\"photo_burst\",\"arguments\":{\"count\":2,\"interval_ms\":10001},\"_mcp\":{\"op_id\":\"burst3\"}}}", json, sizeof(json));
        expect(strstr(json, "OUT_OF_RANGE") != NULL, "a burst interval above 10 seconds is rejected");
    }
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
    expect(strstr(json, "\"format\":\"jpeg\"") != NULL, "fake Live View names the preview format");
    expect(strstr(json, "\"width\":64") != NULL, "fake Live View reports width");
    expect(strstr(json, "\"height\":48") != NULL, "fake Live View reports height");
    expect(strstr(json, "\"pitch\":null") != NULL, "opaque Live View has no pitch");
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
    for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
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
    expect(strstr(json, "\"format\":\"jpeg\"") != NULL, "a copied preview names its format");
    expect(strstr(json, "\"pitch\":null") != NULL, "an opaque preview has no row pitch");
    expect(strstr(json, "\"packing\":null") != NULL, "an opaque preview does not claim yuv422 packing");
    for (tick = 0; tick < 501; tick++) plat_now_ms();
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":495,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_next\",\"arguments\":{\"stream_id\":\"%s\",\"timeout_ms\":500}}}", id);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"timeout\":false") != NULL, "a ready preview is not a timeout");
    expect(strstr(json, "\"waited_ms\":0") != NULL, "a ready preview does not wait out timeout_ms");
    expect(strstr(json, "\"format\":\"jpeg\"") != NULL, "the ready preview is still copied");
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
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":501,\"method\":\"tools/call\",\"params\":{\"name\":\"liveview_stream_next\",\"arguments\":{\"stream_id\":\"%s\",\"timeout_ms\":500}}}", id);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "\"timeout\":false") != NULL, "waiting out the frame interval yields a frame");
    expect(strstr(json, "\"waited_ms\":") != NULL && strstr(json, "\"waited_ms\":0") == NULL, "the successful wait reports a non-zero wait");
    expect(strstr(json, "\"format\":\"jpeg\"") != NULL, "the waited preview is copied");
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
    expect(strstr(json, "UNSUPPORTED") != NULL, "clock cannot be set");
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
    for (i = 0; i < MCP_NONCE; i++) {
        memset(&mcp_nonces[i], 0, sizeof(mcp_nonces[i]));
        mcp_nonces[i].used = 1;
        mcp_nonces[i].op_id[0] = 'p';
        mcp_nonces[i].op_id[1] = (char)('0' + (i / 10));
        mcp_nonces[i].op_id[2] = (char)('0' + (i % 10));
        strncpy(mcp_nonces[i].tool, "fs_mkdir", sizeof(mcp_nonces[i].tool) - 1);
        strncpy(mcp_nonces[i].digest, "occupied", sizeof(mcp_nonces[i].digest) - 1);
        strncpy(mcp_nonces[i].result, "{\"content\":[]}", sizeof(mcp_nonces[i].result) - 1);
    }
    mcp_nonces[MCP_NONCE - 1].used = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":240,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/NKEEP\"},\"_mcp\":{\"op_id\":\"nkeep\"}}}", json, sizeof(json));
    expect(strstr(json, "\"created\"") != NULL, "last nonce slot still runs");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":241,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/NNEW\"},\"_mcp\":{\"op_id\":\"nnew\"}}}", json, sizeof(json));
    expect(strstr(json, "idempotency cache is full") != NULL, "full nonce cache does not run a new mutation");
    rpc("{\"jsonrpc\":\"2.0\",\"id\":242,\"method\":\"tools/call\",\"params\":{\"name\":\"fs_mkdir\",\"arguments\":{\"volume\":\"sd\",\"path\":\"/NKEEP\"},\"_mcp\":{\"op_id\":\"nkeep\"}}}", json, sizeof(json));
    expect(strstr(json, "idempotency cache is full") == NULL, "cached op_id is not evicted");
    expect(strstr(json, "\"created\"") != NULL, "replay returns the first mkdir result");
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
    uint8_t frame[4];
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
    expect(plat_lv_frame(frame, 4, &len, &w, &h, fmt, (int)sizeof(fmt), &trunc, &pitch) == 0, "short frame copies");
    expect(trunc == 1 && w == 64 && h == 48 && len == 4, "short live view buffer is marked truncated");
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
        for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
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
        mcp_video_stop_unknown = 0;
        mcp_video_pending_clip[0] = 0;
        mcp_apply_deferred_expired_lock();
        expect(mcp_lease_finalize_only == 0, "clearing the unfinished clip ends finalize-only");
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
    for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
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
    for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
    rpc("{\"jsonrpc\":\"2.0\",\"id\":559,\"method\":\"tools/call\",\"params\":{\"name\":\"sensors_read\",\"arguments\":{\"ids\":[\"battery_bars_but_this_name_is_far_too_long\"]}}}", json, sizeof(json));
    expect(strstr(json, "sensor id is too long") != NULL && strstr(json, "\"value\"") == NULL, "a long sensor id is not truncated into a sample");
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

static void test_update_digest(void)
{
    char json[2048];
    char grant[96];
    char req[700];
    char id[80];
    char digest[65];
    const char *big_args = "{\"kind\":\"module\",\"manifest\":{\"total_bytes\":\"999999999999\"}}";
    const char *begin_args = "{\"kind\":\"module\",\"manifest\":{\"total_bytes\":\"4\"}}";
    const char *p;
    int i, tick;
    for (tick = 0; tick < 1001; tick++) plat_now_ms();
    for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
    plat_set_profile(4);
    make_grant("upd0", "ml_update_begin", big_args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":570,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"upd0\",\"grant\":\"%s\"}}}", big_args, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "OUT_OF_RANGE") != NULL, "an overflowing update size is rejected");
    make_grant("upd1", "ml_update_begin", begin_args, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":571,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_begin\",\"arguments\":%s,\"_mcp\":{\"op_id\":\"upd1\",\"grant\":\"%s\"}}}", begin_args, grant);
    rpc(req, json, sizeof(json));
    p = strstr(json, "\"update_id\":\"");
    expect(p != NULL, "update begin returns an id");
    if (!p) return;
    p += 13;
    for (i = 0; p[i] && p[i] != '"' && i + 1 < (int)sizeof(id); i++) id[i] = p[i];
    id[i] = 0;
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\"}", id);
    make_grant("upd2", "ml_update_verify", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":572,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_verify\",\"arguments\":{\"update_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd2\",\"grant\":\"%s\"}}}", id, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "has not been received") != NULL, "verify refuses an empty update");
    expect(strcmp(mcp_update_state, "VERIFIED") != 0, "an empty update is not verified");
    for (i = 0; i < MCP_HANDLES; i++) {
        if (mcp_handles[i].used && strcmp(mcp_handles[i].mode, "update") == 0) {
            memcpy(mcp_handles[i].stage, "ABCD", 4);
            mcp_handles[i].received = 4;
            mcp_update_bytes = 4;
        }
    }
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\"}", id);
    make_grant("upd3", "ml_update_verify", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":573,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_verify\",\"arguments\":{\"update_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd3\",\"grant\":\"%s\"}}}", id, grant);
    rpc(req, json, sizeof(json));
    sha256_hex((const uint8_t *)"ABCD", 4, digest);
    expect(strstr(json, digest) != NULL, "verify hashes the staged bytes");
    expect(strcmp(mcp_update_state, "VERIFIED") == 0, "a complete payload can be verified");
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\",\"plan_digest\":\"%s\"}", id, digest);
    make_grant("upd4", "ml_update_commit", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":574,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_commit\",\"arguments\":{\"update_id\":\"%s\",\"plan_digest\":\"%s\"},\"_mcp\":{\"op_id\":\"upd4\",\"grant\":\"%s\"}}}", id, digest, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "package install is not implemented") != NULL, "commit does not pretend to install");
    expect(strcmp(mcp_update_state, "VERIFIED") == 0, "a refused commit leaves the package verified");
    for (i = 0; i < MCP_HANDLES; i++) {
        if (mcp_handles[i].used && strcmp(mcp_handles[i].mode, "update") == 0)
            mcp_handles[i].received = 2;
    }
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\"}", id);
    make_grant("upd5", "ml_update_verify", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":575,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_verify\",\"arguments\":{\"update_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd5\",\"grant\":\"%s\"}}}", id, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "incomplete") != NULL, "verify rejects a short payload");
    expect(strcmp(mcp_update_state, "VERIFIED") != 0, "a short payload is no longer verified");
    snprintf(req, sizeof(req), "{\"update_id\":\"%s\",\"dry_run\":false}", id);
    make_grant("upd6", "ml_update_rollback", req, grant);
    snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":576,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_rollback\",\"arguments\":{\"update_id\":\"%s\",\"dry_run\":false},\"_mcp\":{\"op_id\":\"upd6\",\"grant\":\"%s\"}}}", id, grant);
    rpc(req, json, sizeof(json));
    expect(strstr(json, "rollback is not implemented") != NULL, "rollback does not claim a restore");
    {
        char model[8], serial[16], fw[16], mlver[16], build[48], boot[16];
        plat_identity(model, (int)sizeof(model), serial, (int)sizeof(serial), fw, (int)sizeof(fw),
                      mlver, (int)sizeof(mlver), build, (int)sizeof(build), boot, (int)sizeof(boot));
        snprintf(req, sizeof(req), "{\"update_id\":\"%s\",\"expected_build_id\":\"%s\"}", id, build);
        make_grant("upd7", "ml_update_confirm_boot", req, grant);
        snprintf(req, sizeof(req), "{\"jsonrpc\":\"2.0\",\"id\":577,\"method\":\"tools/call\",\"params\":{\"name\":\"ml_update_confirm_boot\",\"arguments\":{\"update_id\":\"%s\",\"expected_build_id\":\"%s\"},\"_mcp\":{\"op_id\":\"upd7\",\"grant\":\"%s\"}}}", id, build, grant);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "no pending boot") != NULL, "boot confirmation requires an installed update");
        expect(strcmp(mcp_update_state, "BOOT_CONFIRMED") != 0, "boot confirmation does not invent a new boot");
    }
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
    /* Same-size change behind the service's back: caught at the latest on the
     * chunk that reaches the end of the file. */
    plat_fs_write_chunk("B:/DCIM/DL.BIN", 100, (const uint8_t *)"XY", 2);
    expect(mcp_wire(MCP_SUB_BULK_READ, handle, 4096, 0, 4096, NULL, 0, out, sizeof(out), &out_len, &rc) == 0,
           "middle chunk without a service mutation");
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
    expect(strstr(json, "string field too long") != NULL && strstr(json, "\"plan\"") == NULL, "an overlong module_id is rejected, not planned");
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
            for (tick = 0; tick < MCP_NONCE; tick++) mcp_nonces[tick].used = 0;
        }
        snprintf(req, sizeof(req),
                 "{\"jsonrpc\":\"2.0\",\"id\":%d,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":{},\"_mcp\":{\"op_id\":\"disp%d\"}}}",
                 9000 + i, name, i);
        rpc(req, json, sizeof(json));
        expect(strstr(json, "tool has no dispatcher") == NULL, name);
    }
}

int main(void)
{
    test_json();
    test_path();
    test_hello_and_info();
    test_event_seq_cursor();
    test_fs_and_policy();
    test_ram();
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
    test_sensor_watch();
    test_update_digest();
    test_batch_rollback();
    test_ml_batch_rollback();
    test_no_space();
    test_journal_boundaries();
    test_delete_space();
    test_short_and_alloc();
    test_nonce_kept();
    test_journal_restore();
    test_wire_submit_fetch();
    test_bulk_read_etag();
    test_patch_ranges();
    test_module_guard();
    test_every_tool_dispatches();
    if (fails) {
        fprintf(stderr, "%d failures\n", fails);
        return 1;
    }
    printf("ok\n");
    return 0;
}
