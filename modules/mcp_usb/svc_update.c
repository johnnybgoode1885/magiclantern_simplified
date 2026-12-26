#include "mcp_priv.h"
#include "../rawusb/rawusb.h"

#define UPD_MAX_FILES 8
#define UPD_HDR 6
#define UPD_MAC 32
#define UPD_CHUNK 65536u
/* rawusb upload record: length, 9-byte name, CRC-32, then the file. */
#define UPD_REC 17u
#define UPD_SYMBOLS "ML/MODULES/5D4_133.SYM"
#define UPD_CORE "AUTOEXEC.BIN"
#define UPD_PROBE "ML/MODULES/RAWPROBE.MO"

typedef struct {
    char path[80];
    char native[96];
    char sha[65];
    char oldsha[65];
    char backup[96];
    uint32_t size;
    uint32_t off;
    int had_old;
    int hash_unknown;
} upd_file;

static upd_file upd_files[UPD_MAX_FILES];
static int upd_nfiles;
static char upd_kind[12];
static char upd_to_build[48];
static char upd_stage[160];
static char upd_vol[4];
static char upd_boot[32];
static int upd_journal_bad;
/* created_ms of the newest package used since the camera started. */
static char upd_last_ms[14], upd_made[14];
static uint32_t upd_payload_off;
static uint32_t upd_payload_len;

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void trim_id(char *s)
{
    int n;
    if (!s) return;
    n = (int)strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
}

static int parse_u32_digits(const char *s, uint32_t *out)
{
    uint32_t v = 0;
    int i;
    if (!s || !s[0]) return -1;
    for (i = 0; s[i]; i++) {
        uint32_t d;
        if (s[i] < '0' || s[i] > '9') return -1;
        d = (uint32_t)(s[i] - '0');
        if (v > 429496729u || (v == 429496729u && d > 5)) return -1;
        v = v * 10u + d;
    }
    *out = v;
    return 0;
}

static int hex64(const char *s)
{
    int i;
    if (!s) return 0;
    for (i = 0; i < 64; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return s[64] == 0;
}

static void hex_of(const uint8_t *d, char out[65])
{
    static const char *hexd = "0123456789abcdef";
    int i;
    for (i = 0; i < 32; i++) {
        out[i * 2] = hexd[d[i] >> 4];
        out[i * 2 + 1] = hexd[d[i] & 15];
    }
    out[64] = 0;
}

static int durable_state(const char *st)
{
    return strcmp(st, "PREPARED") == 0 || strcmp(st, "COMMITTING") == 0 ||
           strcmp(st, "INSTALLED_PENDING_BOOT") == 0 || strcmp(st, "BOOT_CONFIRMED") == 0 ||
           strcmp(st, "ROLLING_BACK") == 0 || strcmp(st, "ROLLED_BACK") == 0 ||
           strcmp(st, "RECOVERY_REQUIRED") == 0;
}

static int verified_state(const char *st)
{
    return strcmp(st, "VERIFIED") == 0 || strcmp(st, "INSTALLED_PENDING_BOOT") == 0 ||
           strcmp(st, "BOOT_CONFIRMED") == 0;
}

static mcp_handle *update_handle(void)
{
    int i;
    for (i = 0; i < MCP_HANDLES; i++) {
        if (mcp_handles[i].used && strcmp(mcp_handles[i].mode, "update") == 0)
            return &mcp_handles[i];
    }
    return NULL;
}

static void release_update_handles(void)
{
    int i;
    for (i = 0; i < MCP_HANDLES; i++) {
        if (mcp_handles[i].used && strcmp(mcp_handles[i].mode, "update") == 0)
            mcp_handle_release(&mcp_handles[i]);
    }
}

char mcp_ml_drive(void)
{
    char drive = plat_ml_drive();
    if (drive) return drive;
    if (plat_fs_exists("B:/ML") || plat_fs_exists("B:/AUTOEXEC.BIN")) return 'B';
    if (plat_fs_exists("A:/ML") || plat_fs_exists("A:/AUTOEXEC.BIN")) return 'A';
    if (plat_fs_present("sd")) return 'B';
    if (plat_fs_present("cf")) return 'A';
    return 'B';
}

static void vol_of(char drive, char *vol, int cap)
{
    if (cap < 3) return;
    if (drive == 'A') {
        vol[0] = 'c'; vol[1] = 'f'; vol[2] = 0;
    } else {
        vol[0] = 's'; vol[1] = 'd'; vol[2] = 0;
    }
}

static void join_dir(char drive, const char *logical, char *out, int cap)
{
    mcp_out o;
    mcp_out_init(&o, out, cap);
    mcp_putc(&o, drive);
    mcp_putc(&o, ':');
    mcp_puts(&o, logical);
}

static int ensure_dir(char drive, const char *logical)
{
    char native[32];
    join_dir(drive, logical, native, (int)sizeof(native));
    if (plat_fs_exists(native)) return 0;
    return plat_fs_mkdir(native);
}

static int hash_range(const char *native, uint32_t off, uint32_t len, char hex[65])
{
    sha256_ctx ctx;
    uint8_t digest[32];
    uint32_t done = 0, cap = len < UPD_CHUNK ? len : UPD_CHUNK;
    uint8_t *buf = plat_alloc(cap ? cap : 1);
    if (!buf) return -1;
    sha256_init(&ctx);
    while (done < len) {
        uint32_t chunk = len - done, got = 0;
        if (chunk > cap) chunk = cap;
        if (plat_fs_read(native, off + done, buf, chunk, &got) < 0 || got != chunk) {
            plat_free(buf);
            return -1;
        }
        sha256_update(&ctx, buf, chunk);
        done += chunk;
    }
    plat_free(buf);
    sha256_final(&ctx, digest);
    hex_of(digest, hex);
    return 0;
}

/* The whole package in memory, with room to add the rawusb records. */
static uint8_t *load_package(const char *native, uint32_t len, mcp_err *err)
{
    uint32_t got = 0;
    uint8_t *pkg = plat_alloc(len + UPD_MAX_FILES * UPD_REC);
    if (!pkg) {
        mcp_err_set(err, "QUOTA_EXCEEDED", "no memory for the update package", 1, "not_applied");
        return NULL;
    }
    if (plat_fs_read(native, 0, pkg, len, &got) < 0 || got != len) {
        plat_free(pkg);
        mcp_err_set(err, "IO_ERROR", "package read failed", 1, "not_applied");
        return NULL;
    }
    return pkg;
}

static int skip_ws(const char *s, int n, int i)
{
    while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
    return i;
}

static int skip_string(const char *s, int n, int *ip)
{
    int i = *ip;
    if (i >= n || s[i] != '"') return -1;
    i++;
    while (i < n) {
        if (s[i] == '\\') {
            i += 2;
            continue;
        }
        if (s[i] == '"') {
            *ip = i + 1;
            return 0;
        }
        i++;
    }
    return -1;
}

static int skip_value(const char *s, int n, int *ip)
{
    int i = skip_ws(s, n, *ip);
    int depth;
    char open, close;
    if (i >= n) return -1;
    if (s[i] == '"') {
        *ip = i;
        return skip_string(s, n, ip);
    }
    if (s[i] == '{' || s[i] == '[') {
        open = s[i];
        close = open == '{' ? '}' : ']';
        depth = 1;
        i++;
        while (i < n && depth) {
            if (s[i] == '"') {
                *ip = i;
                if (skip_string(s, n, ip) < 0) return -1;
                i = *ip;
                continue;
            }
            if (s[i] == open) depth++;
            else if (s[i] == close) depth--;
            i++;
        }
        if (depth) return -1;
        *ip = i;
        return 0;
    }
    while (i < n && s[i] != ',' && s[i] != ']' && s[i] != '}' &&
           s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r')
        i++;
    *ip = i;
    return 0;
}

static int path_allowed(const char *kind, const char *path, char *canon, int cap)
{
    char tmp[80];
    int i, n = 0;
    if (!path || !path[0] || cap < 16) return -1;
    if (path[0] == '/') path++;
    for (i = 0; path[i] && n + 1 < (int)sizeof(tmp); i++) {
        char c = path[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (c == '\\' || c == ':' || c == '*' || c == '?' || (c == '.' && path[i + 1] == '.')) return -1;
        tmp[n++] = c;
    }
    if (path[i]) return -1;
    tmp[n] = 0;
    if (strcmp(tmp, UPD_CORE) == 0 || strcmp(tmp, UPD_SYMBOLS) == 0) {
        if (strcmp(kind, "core") != 0 && strcmp(kind, "bundle") != 0) return -1;
        strncpy(canon, tmp, (size_t)cap - 1);
        canon[cap - 1] = 0;
        return 0;
    }
    if (strncmp(tmp, "ML/MODULES/", 11) == 0) {
        const char *name = tmp + 11;
        int base = 0;
        if (strcmp(kind, "core") == 0) return -1;
        if (strchr(name, '/')) return -1;
        while (name[base] && name[base] != '.') {
            char c = name[base];
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return -1;
            base++;
        }
        if (base < 1 || base > 8) return -1;
        if (strcmp(name + base, ".MO") != 0) return -1;
        strncpy(canon, tmp, (size_t)cap - 1);
        canon[cap - 1] = 0;
        return 0;
    }
    return -1;
}

static int from_build_ok(const char *raw, int rawlen, const char *build)
{
    int i = 0;
    int matched = 0;
    if (!raw || rawlen < 2 || raw[0] != '[') return 0;
    i = 1;
    while (i < rawlen) {
        char item[48];
        int n = 0;
        i = skip_ws(raw, rawlen, i);
        if (i < rawlen && raw[i] == ']') break;
        if (i >= rawlen || raw[i] != '"') return 0;
        i++;
        while (i < rawlen && raw[i] != '"') {
            if (raw[i] == '\\' || n + 1 >= (int)sizeof(item)) return 0;
            item[n++] = raw[i++];
        }
        if (i >= rawlen || raw[i] != '"') return 0;
        item[n] = 0;
        i++;
        trim_id(item);
        if (strcmp(item, "*") == 0 || strcmp(item, build) == 0) matched = 1;
        i = skip_ws(raw, rawlen, i);
        if (i < rawlen && raw[i] == ',') i++;
    }
    return matched;
}

static int parse_files(const char *raw, int rawlen, const char *kind, uint32_t payload_len, mcp_err *err)
{
    int i = 0;
    uint32_t off = 0;
    upd_nfiles = 0;
    if (!raw || rawlen < 2 || raw[0] != '[') {
        mcp_err_set(err, "INVALID_ARGUMENT", "manifest.files must be an array", 0, "not_applied");
        return -1;
    }
    i = 1;
    while (i < rawlen) {
        int start, end;
        jobject fo;
        mcp_err perr;
        char path[80], size_s[24], sha[80], canon[80];
        uint32_t size = 0;
        int fi;
        i = skip_ws(raw, rawlen, i);
        if (i < rawlen && raw[i] == ']') break;
        if (upd_nfiles >= UPD_MAX_FILES) {
            mcp_err_set(err, "OUT_OF_RANGE", "too many package files", 0, "not_applied");
            return -1;
        }
        if (i >= rawlen || raw[i] != '{') {
            mcp_err_set(err, "INVALID_ARGUMENT", "manifest file entry must be an object", 0, "not_applied");
            return -1;
        }
        start = i;
        if (skip_value(raw, rawlen, &i) < 0) {
            mcp_err_set(err, "INVALID_ARGUMENT", "manifest file entry is truncated", 0, "not_applied");
            return -1;
        }
        end = i;
        memset(&perr, 0, sizeof(perr));
        if (json_parse_object(raw + start, end - start, &fo, &perr) < 0) {
            mcp_err_set(err, "INVALID_ARGUMENT", "manifest file entry is not valid", 0, "not_applied");
            return -1;
        }
        for (fi = 0; fi < fo.n; fi++) {
            if (strcmp(fo.f[fi].key, "path") != 0 && strcmp(fo.f[fi].key, "size") != 0 &&
                strcmp(fo.f[fi].key, "sha256") != 0) {
                mcp_err_set(err, "INVALID_ARGUMENT", "unknown manifest file field", 0, "not_applied");
                return -1;
            }
        }
        if (json_get_str(&fo, "path", path, sizeof(path), 1, err) < 0) return -1;
        if (json_get_str(&fo, "size", size_s, sizeof(size_s), 1, err) < 0) return -1;
        if (json_get_str(&fo, "sha256", sha, sizeof(sha), 1, err) < 0) return -1;
        if (parse_u32_digits(size_s, &size) < 0 || size == 0) {
            mcp_err_set(err, "INVALID_ARGUMENT", "manifest file size must be a positive digit string", 0, "not_applied");
            return -1;
        }
        if (!hex64(sha)) {
            mcp_err_set(err, "INVALID_ARGUMENT", "manifest file sha256 must be 64 lowercase hex characters", 0, "not_applied");
            return -1;
        }
        if (path_allowed(kind, path, canon, (int)sizeof(canon)) < 0) {
            mcp_err_set(err, "PERMISSION_DENIED", "package path is not an allowed ML install target", 0, "not_applied");
            return -1;
        }
        for (fi = 0; fi < upd_nfiles; fi++) {
            if (strcmp(upd_files[fi].path, canon) == 0) {
                mcp_err_set(err, "INVALID_ARGUMENT", "duplicate package path", 0, "not_applied");
                return -1;
            }
        }
        if (off > payload_len || size > payload_len - off) {
            mcp_err_set(err, "CONFLICT", "package payload is shorter than the manifest", 0, "not_applied");
            return -1;
        }
        memset(&upd_files[upd_nfiles], 0, sizeof(upd_files[0]));
        strncpy(upd_files[upd_nfiles].path, canon, sizeof(upd_files[0].path) - 1);
        strncpy(upd_files[upd_nfiles].sha, sha, sizeof(upd_files[0].sha) - 1);
        upd_files[upd_nfiles].size = size;
        upd_files[upd_nfiles].off = off;
        off += size;
        upd_nfiles++;
        i = skip_ws(raw, rawlen, i);
        if (i < rawlen && raw[i] == ',') i++;
    }
    if (upd_nfiles == 0) {
        mcp_err_set(err, "INVALID_ARGUMENT", "manifest.files must not be empty", 0, "not_applied");
        return -1;
    }
    if (off != payload_len) {
        mcp_err_set(err, "CONFLICT", "package payload length does not match the manifest", 0, "not_applied");
        return -1;
    }
    /* The core and its symbols only work as a pair, so they are only accepted as one. */
    if (strcmp(kind, "core") == 0 || strcmp(kind, "bundle") == 0) {
        if (upd_nfiles < 2 || strcmp(upd_files[0].path, UPD_SYMBOLS) != 0 ||
            strcmp(upd_files[upd_nfiles - 1].path, UPD_CORE) != 0) {
            mcp_err_set(err, "INVALID_ARGUMENT", "a core package must start with 5D4_133.SYM and end with AUTOEXEC.BIN", 0, "not_applied");
            return -1;
        }
    }
    if (strcmp(kind, "probe") == 0 && (upd_nfiles != 1 || strcmp(upd_files[0].path, UPD_PROBE) != 0)) {
        mcp_err_set(err, "INVALID_ARGUMENT", "a probe package must contain only RAWPROBE.MO", 0, "not_applied");
        return -1;
    }
    return 0;
}

static int power_and_idle(mcp_err *err)
{
    int pct = 0, bars = 0;
    if (plat_is_recording() || plat_lv_on() || plat_playback_active()) {
        mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "update requires idle camera with Live View off", 0, "not_applied");
        return -1;
    }
    if (plat_battery_percent(&pct) == 0) {
        if (pct < 70) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "battery is below the 70 percent update threshold", 0, "not_applied");
            return -1;
        }
        return 0;
    }
    if (plat_battery_bars(&bars) == 0) {
        if (bars < 2) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "battery bars are below the update threshold", 0, "not_applied");
            return -1;
        }
        return 0;
    }
    mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "battery level is unknown", 0, "not_applied");
    return -1;
}

static int space_ok(uint32_t extra, mcp_err *err)
{
    uint64_t free_bytes = 0, total = 0, need = extra;
    int writable = 0, i;
    uint32_t gen = 0;
    if (plat_fs_space(upd_vol[0] ? upd_vol : "sd", &free_bytes, &total, &writable, &gen) < 0 || !writable) {
        mcp_err_set(err, "NO_SPACE", "update volume is not writable", 0, "not_applied");
        return -1;
    }
    for (i = 0; i < upd_nfiles; i++) {
        int is_dir = 0;
        uint32_t sz = 0;
        if (plat_fs_probe(upd_files[i].native, &is_dir, &sz) == 0 && !is_dir)
            need += sz;
    }
    if (free_bytes < need) {
        mcp_err_set(err, "NO_SPACE", "insufficient free space for staging and backup", 0, "not_applied");
        return -1;
    }
    return 0;
}

static void native_targets(char drive)
{
    int i;
    /* rawusb keeps the previous file beside the new one, as .bak. */
    for (i = 0; i < upd_nfiles; i++) {
        mcp_out o;
        char *dot;
        mcp_out_init(&o, upd_files[i].native, (int)sizeof(upd_files[i].native));
        mcp_putc(&o, drive);
        mcp_puts(&o, ":/");
        mcp_puts(&o, upd_files[i].path);
        strcpy(upd_files[i].backup, upd_files[i].native);
        dot = strrchr(upd_files[i].backup, '.');
        if (dot) strcpy(dot, ".BAK");
    }
}

static int journal_paths(char drive, char *a, int acap, char *b, int bcap)
{
    join_dir(drive, "/MCPUPD/STATE", a, acap);
    join_dir(drive, "/MCPUPD/STATE2", b, bcap);
    return 0;
}

static int journal_write(char drive, const char *state)
{
    char path[32], path2[32], body[2048];
    mcp_out o;
    int i;
    if (ensure_dir(drive, "/MCPUPD") < 0) return -1;
    journal_paths(drive, path, (int)sizeof(path), path2, (int)sizeof(path2));
    mcp_out_init(&o, body, (int)sizeof(body));
    mcp_puts(&o, "MCPUPD1\n");
    mcp_puts(&o, state);
    mcp_putc(&o, '\n');
    mcp_puts(&o, mcp_update_id);
    mcp_putc(&o, '\n');
    mcp_puts(&o, upd_to_build);
    mcp_putc(&o, '\n');
    mcp_puts(&o, upd_kind[0] ? upd_kind : "module");
    mcp_putc(&o, '\n');
    mcp_puts(&o, upd_boot);
    mcp_putc(&o, '\n');
    mcp_put_u32(&o, (uint32_t)upd_nfiles);
    mcp_putc(&o, '\n');
    for (i = 0; i < upd_nfiles; i++) {
        mcp_puts(&o, upd_files[i].path);
        mcp_putc(&o, '|');
        mcp_putc(&o, upd_files[i].had_old ? '1' : '0');
        mcp_putc(&o, '|');
        mcp_puts(&o, upd_files[i].backup);
        mcp_putc(&o, '|');
        mcp_puts(&o, upd_files[i].had_old && hex64(upd_files[i].oldsha) ? upd_files[i].oldsha :
                     upd_files[i].hash_unknown ? "?" : "-");
        mcp_putc(&o, '\n');
    }
    if (o.err) return -1;
    if (plat_fs_write_all(path, (const uint8_t *)body, (uint32_t)o.len) < 0) return -1;
    if (plat_fs_write_all(path2, (const uint8_t *)body, (uint32_t)o.len) < 0) return -1;
    return 0;
}

static int journal_load_one(const char *path)
{
    uint8_t buf[2048];
    uint32_t got = 0, size = 0;
    int is_dir = 0;
    char *line, *save;
    uint32_t nfiles = 0;
    int i;
    if (!plat_fs_exists(path)) return -1;
    if (plat_fs_probe(path, &is_dir, &size) < 0 || is_dir || size == 0 || size >= sizeof(buf)) return -1;
    if (plat_fs_read(path, 0, buf, size, &got) < 0 || got != size) return -1;
    buf[got] = 0;
    line = (char *)buf;
    if (strncmp(line, "MCPUPD1\n", 8) != 0) return -1;
    save = line + 8;
    line = strchr(save, '\n');
    if (!line) return -1;
    *line = 0;
    strncpy(mcp_update_state, save, sizeof(mcp_update_state) - 1);
    mcp_update_state[sizeof(mcp_update_state) - 1] = 0;
    save = line + 1;
    line = strchr(save, '\n');
    if (!line) return -1;
    *line = 0;
    strncpy(mcp_update_id, save, sizeof(mcp_update_id) - 1);
    mcp_update_id[sizeof(mcp_update_id) - 1] = 0;
    save = line + 1;
    line = strchr(save, '\n');
    if (!line) return -1;
    *line = 0;
    strncpy(upd_to_build, save, sizeof(upd_to_build) - 1);
    upd_to_build[sizeof(upd_to_build) - 1] = 0;
    save = line + 1;
    line = strchr(save, '\n');
    if (!line) return -1;
    *line = 0;
    strncpy(upd_kind, save, sizeof(upd_kind) - 1);
    upd_kind[sizeof(upd_kind) - 1] = 0;
    save = line + 1;
    line = strchr(save, '\n');
    if (!line) return -1;
    *line = 0;
    /* The previous writer stored nfiles here and no boot id. */
    if (parse_u32_digits(save, &nfiles) == 0) {
        upd_boot[0] = 0;
    } else {
        strncpy(upd_boot, save, sizeof(upd_boot) - 1);
        upd_boot[sizeof(upd_boot) - 1] = 0;
        save = line + 1;
        line = strchr(save, '\n');
        if (!line) return -1;
        *line = 0;
        if (parse_u32_digits(save, &nfiles) < 0) return -1;
    }
    if (nfiles > UPD_MAX_FILES) return -1;
    upd_nfiles = (int)nfiles;
    save = line + 1;
    for (i = 0; i < upd_nfiles; i++) {
        char *bar1, *bar2;
        line = strchr(save, '\n');
        if (!line) return -1;
        *line = 0;
        bar1 = strchr(save, '|');
        if (!bar1) return -1;
        *bar1 = 0;
        bar2 = strchr(bar1 + 1, '|');
        if (!bar2) return -1;
        *bar2 = 0;
        {
            char *bar3 = strchr(bar2 + 1, '|');
            memset(&upd_files[i], 0, sizeof(upd_files[i]));
            strncpy(upd_files[i].path, save, sizeof(upd_files[i].path) - 1);
            upd_files[i].had_old = bar1[1] == '1';
            if (!bar3) {
                /* Previous journal: path|had_old|backup, with no pre-image hash. */
                strncpy(upd_files[i].backup, bar2 + 1, sizeof(upd_files[i].backup) - 1);
                upd_files[i].hash_unknown = upd_files[i].had_old;
            } else {
                *bar3 = 0;
                strncpy(upd_files[i].backup, bar2 + 1, sizeof(upd_files[i].backup) - 1);
                /* An empty hash is the same as '-': that file was not replaced yet. */
                if (upd_files[i].had_old && strcmp(bar3 + 1, "?") == 0)
                    upd_files[i].hash_unknown = 1;
                else if (upd_files[i].had_old && bar3[1] && strcmp(bar3 + 1, "-") != 0) {
                    if (!hex64(bar3 + 1)) return -1;
                    strncpy(upd_files[i].oldsha, bar3 + 1, sizeof(upd_files[i].oldsha) - 1);
                }
            }
        }
        {
            char canon[80];
            /* A torn or edited journal must not aim rollback at another file. */
            if (path_allowed(upd_kind[0] ? upd_kind : "bundle", upd_files[i].path, canon, (int)sizeof(canon)) < 0 ||
                strcmp(canon, upd_files[i].path) != 0)
                return -1;
        }
        save = line + 1;
    }
    mcp_update_used = 1;
    return 0;
}

static char journal_drive(void)
{
    char drive = mcp_ml_drive(), a[32], b[32];
    journal_paths(drive, a, (int)sizeof(a), b, (int)sizeof(b));
    return plat_fs_exists(a) || plat_fs_exists(b) ? drive : 0;
}

void mcp_update_load(void)
{
    char drive = journal_drive();
    char path[32], path2[32];
    mcp_update_stale = 0;
    upd_journal_bad = 0;
    if (!drive) return;
    journal_paths(drive, path, (int)sizeof(path), path2, (int)sizeof(path2));
    if (journal_load_one(path) < 0 && journal_load_one(path2) < 0) {
        /* A journal that is present and unreadable must not look idle. */
        mcp_update_used = 1;
        strncpy(mcp_update_state, "RECOVERY_REQUIRED", sizeof(mcp_update_state) - 1);
        mcp_update_state[sizeof(mcp_update_state) - 1] = 0;
        upd_nfiles = 0;
        upd_journal_bad = 1;
        return;
    }
    upd_vol[0] = drive == 'A' ? 'c' : 's';
    upd_vol[1] = drive == 'A' ? 'f' : 'd';
    upd_vol[2] = 0;
    native_targets(drive);
}

static const char *on_card(const upd_file *f)
{
    char hex[65];
    uint32_t size = 0;
    int is_dir = 0;
    if (!plat_fs_exists(f->native)) return "missing";
    if (plat_fs_probe(f->native, &is_dir, &size) < 0 || is_dir ||
        hash_range(f->native, 0, size, hex) < 0) return "unreadable";
    if (f->had_old && strcmp(hex, f->oldsha) == 0) return "previous";
    /* The new hash is not in the journal, so it is unknown after a restart. */
    return f->sha[0] && strcmp(hex, f->sha) == 0 ? "new" : "other";
}

static int restore_backups(char drive)
{
    int i, failed = 0;
    native_targets(drive);
    for (i = 0; i < upd_nfiles; i++) {
        if (upd_files[i].had_old) {
            char tmp[96], hex[65];
            mcp_out o;
            int is_dir = 0;
            uint32_t bsz = 0;
            mcp_out_init(&o, tmp, (int)sizeof(tmp));
            mcp_putc(&o, drive);
            mcp_puts(&o, ":/MCPSTG/TRST");
            mcp_put_u32(&o, (uint32_t)i);
            /* The hash is journaled before this file is replaced. */
            if (upd_files[i].hash_unknown) {
                failed = 1;
                continue;
            }
            if (!hex64(upd_files[i].oldsha)) {
                /* No hash means this file should still be the pre-image. Prove it. */
                if (!plat_fs_exists(upd_files[i].native)) {
                    failed = 1;
                    continue;
                }
                if (plat_fs_exists(upd_files[i].backup)) {
                    char livehex[65];
                    int live_dir = 0, bak_dir = 0;
                    uint32_t lsz = 0, bak_sz = 0;
                    if (plat_fs_probe(upd_files[i].native, &live_dir, &lsz) < 0 || live_dir ||
                        plat_fs_probe(upd_files[i].backup, &bak_dir, &bak_sz) < 0 || bak_dir ||
                        lsz != bak_sz ||
                        hash_range(upd_files[i].native, 0, lsz, livehex) < 0 ||
                        hash_range(upd_files[i].backup, 0, bak_sz, hex) < 0 ||
                        strcmp(livehex, hex) != 0)
                        failed = 1;
                }
                continue;
            }
            if (plat_fs_exists(upd_files[i].native) &&
                plat_fs_probe(upd_files[i].native, &is_dir, &bsz) == 0 && !is_dir &&
                hash_range(upd_files[i].native, 0, bsz, hex) == 0 &&
                strcmp(hex, upd_files[i].oldsha) == 0)
                continue;
            if (!plat_fs_exists(upd_files[i].backup) ||
                plat_fs_probe(upd_files[i].backup, &is_dir, &bsz) < 0 || is_dir ||
                hash_range(upd_files[i].backup, 0, bsz, hex) < 0 ||
                strcmp(hex, upd_files[i].oldsha) != 0) {
                failed = 1;
                continue;
            }
            if (plat_fs_exists(tmp)) plat_fs_remove(tmp);
            if (plat_fs_copy(upd_files[i].backup, tmp) < 0 ||
                hash_range(tmp, 0, bsz, hex) < 0 || strcmp(hex, upd_files[i].oldsha) != 0) {
                if (plat_fs_exists(tmp)) plat_fs_remove(tmp);
                failed = 1;
                continue;
            }
            if (plat_fs_exists(upd_files[i].native) && plat_fs_remove(upd_files[i].native) < 0) {
                plat_fs_remove(tmp);
                failed = 1;
                continue;
            }
            if (plat_fs_rename(tmp, upd_files[i].native) < 0) {
                /* The verified copy stays in staging if the rename fails. */
                failed = 1;
            }
        } else if (plat_fs_exists(upd_files[i].native)) {
            if (plat_fs_remove(upd_files[i].native) < 0) failed = 1;
        }
    }
    return failed ? -1 : 0;
}

void mcp_update_boot(void)
{
    char drive = journal_drive();
    if (!drive) return;
    mcp_update_load();
    if (!mcp_update_used) return;
    if (upd_journal_bad) return;
    /* PREPARED is written before any target is replaced. */
    if (strcmp(mcp_update_state, "PREPARED") == 0) {
        strncpy(mcp_update_state, "ROLLED_BACK", sizeof(mcp_update_state) - 1);
        journal_write(drive, mcp_update_state);
    } else if (strcmp(mcp_update_state, "COMMITTING") == 0 ||
               strcmp(mcp_update_state, "ROLLING_BACK") == 0 ||
               strcmp(mcp_update_state, "RECOVERY_REQUIRED") == 0) {
        if (restore_backups(drive) < 0) {
            strncpy(mcp_update_state, "RECOVERY_REQUIRED", sizeof(mcp_update_state) - 1);
        } else {
            strncpy(mcp_update_state, "ROLLED_BACK", sizeof(mcp_update_state) - 1);
        }
        journal_write(drive, mcp_update_state);
    }
}

static int parse_package(const uint8_t *pkg, uint32_t total, const char *begin_kind, mcp_err *err)
{
    uint8_t expect[32];
    const uint8_t *key = mcp_session_key();
    uint32_t man_len, pay_len;
    char *man;
    jobject man_obj;
    mcp_err perr;
    const jfield *files, *froms, *sig;
    char kind[12], platform[16], fw[16], abi[16], to_build[48], total_s[24], boot_id[32], made[16];
    int32_t schema = 0, cfg = 0;
    char model[32], serial[32], pfw[32], mlver[48], build[48], boot[32];
    int i;
    if (total < UPD_HDR + 4 + 4 + UPD_MAC) {
        mcp_err_set(err, "INVALID_ARGUMENT", "update package is too small", 0, "not_applied");
        return -1;
    }
    if (memcmp(pkg, "MLPK1\n", 6) != 0) {
        mcp_err_set(err, "INVALID_ARGUMENT", "update package magic is not MLPK1", 0, "not_applied");
        return -1;
    }
    man_len = rd_u32(pkg + UPD_HDR);
    if (man_len == 0 || man_len > MCP_JSON_MAX) {
        mcp_err_set(err, "INVALID_ARGUMENT", "package manifest length is invalid", 0, "not_applied");
        return -1;
    }
    if (UPD_HDR + 4 + man_len + 4 + UPD_MAC > total) {
        mcp_err_set(err, "CONFLICT", "update payload is incomplete", 0, "not_applied");
        return -1;
    }
    pay_len = rd_u32(pkg + UPD_HDR + 4 + man_len);
    if (pay_len > MCP_FILE_STAGE_MAX || UPD_HDR + 4 + man_len + 4 + pay_len + UPD_MAC != total) {
        mcp_err_set(err, "CONFLICT", "package length does not match the staged size", 0, "not_applied");
        return -1;
    }
    if (!key || hmac_sha256(key, 32, pkg, total - UPD_MAC, expect) < 0) {
        mcp_err_set(err, "PERMISSION_DENIED", "package signature could not be checked", 0, "not_applied");
        return -1;
    }
    if (!ct_equal(pkg + total - UPD_MAC, expect, 32)) {
        mcp_err_set(err, "PERMISSION_DENIED", "package signature mismatch", 0, "not_applied");
        return -1;
    }
    man = plat_alloc(man_len + 1);
    if (!man) {
        mcp_err_set(err, "QUOTA_EXCEEDED", "manifest allocation failed", 1, "not_applied");
        return -1;
    }
    memcpy(man, pkg + UPD_HDR + 4, man_len);
    man[man_len] = 0;
    memset(&perr, 0, sizeof(perr));
    if (json_parse_object(man, (int)man_len, &man_obj, &perr) < 0) {
        plat_free(man);
        mcp_err_set(err, "INVALID_ARGUMENT", "package manifest is not a valid object", 0, "not_applied");
        return -1;
    }
    for (i = 0; i < man_obj.n; i++) {
        const char *k = man_obj.f[i].key;
        if (strcmp(k, "schema_version") && strcmp(k, "kind") && strcmp(k, "platform") &&
            strcmp(k, "canon_firmware") && strcmp(k, "from_build_ids") && strcmp(k, "to_build_id") &&
            strcmp(k, "module_abi") && strcmp(k, "config_schema_version") && strcmp(k, "total_bytes") &&
            strcmp(k, "files") && strcmp(k, "signature") && strcmp(k, "boot_id") && strcmp(k, "created_ms")) {
            plat_free(man);
            mcp_err_set(err, "INVALID_ARGUMENT", "unknown package manifest field", 0, "not_applied");
            return -1;
        }
    }
    if (json_get_i32(&man_obj, "schema_version", &schema, 1, err) < 0 ||
        json_get_str(&man_obj, "kind", kind, sizeof(kind), 1, err) < 0 ||
        json_get_str(&man_obj, "platform", platform, sizeof(platform), 1, err) < 0 ||
        json_get_str(&man_obj, "canon_firmware", fw, sizeof(fw), 1, err) < 0 ||
        json_get_str(&man_obj, "to_build_id", to_build, sizeof(to_build), 1, err) < 0 ||
        json_get_str(&man_obj, "module_abi", abi, sizeof(abi), 1, err) < 0 ||
        json_get_i32(&man_obj, "config_schema_version", &cfg, 1, err) < 0 ||
        json_get_str(&man_obj, "boot_id", boot_id, sizeof(boot_id), 1, err) < 0 ||
        json_get_str(&man_obj, "created_ms", made, sizeof(made), 1, err) < 0 ||
        json_get_str(&man_obj, "total_bytes", total_s, sizeof(total_s), 1, err) < 0) {
        plat_free(man);
        return -1;
    }
    files = json_get(&man_obj, "files");
    froms = json_get(&man_obj, "from_build_ids");
    sig = json_get(&man_obj, "signature");
    if (schema != 1 || cfg != 1 || strcmp(abi, "module-8") != 0) {
        plat_free(man);
        mcp_err_set(err, "CONFLICT", "package ABI or schema is incompatible", 0, "not_applied");
        return -1;
    }
    if (strcmp(kind, begin_kind) != 0) {
        plat_free(man);
        mcp_err_set(err, "CONFLICT", "package kind does not match the staged update", 0, "not_applied");
        return -1;
    }
    plat_identity(model, sizeof(model), serial, sizeof(serial), pfw, sizeof(pfw),
                  mlver, sizeof(mlver), build, sizeof(build), boot, sizeof(boot));
    trim_id(build);
    trim_id(to_build);
    if (strcmp(platform, "5D4.133") != 0 || strcmp(fw, pfw) != 0) {
        plat_free(man);
        mcp_err_set(err, "CONFLICT", "package platform or Canon firmware mismatch", 0, "not_applied");
        return -1;
    }
    if (!froms || froms->type != JV_ARR || !from_build_ok(froms->raw, froms->rawlen, build)) {
        plat_free(man);
        mcp_err_set(err, "CONFLICT", "package is not compatible with the running build", 0, "not_applied");
        return -1;
    }
    /* One start, one use: a package kept from earlier cannot be installed again. */
    for (i = 0; made[i] >= '0' && made[i] <= '9'; i++);
    if (i != 13 || made[i]) {
        plat_free(man);
        mcp_err_set(err, "INVALID_ARGUMENT", "created_ms must be 13 digits", 0, "not_applied");
        return -1;
    }
    if (!mcp_boot_id[0] || strcmp(boot_id, mcp_boot_id) != 0 || strcmp(made, upd_last_ms) <= 0) {
        plat_free(man);
        mcp_err_set(err, "CONFLICT", "package was already used, or was made for another camera start", 0, "not_applied");
        return -1;
    }
    if (sig) {
        jobject so;
        char alg[24], key_id[24];
        memset(&perr, 0, sizeof(perr));
        if (sig->type != JV_OBJ || !sig->raw ||
            json_parse_object(sig->raw, sig->rawlen, &so, &perr) < 0 ||
            json_get_str(&so, "algorithm", alg, sizeof(alg), 1, err) < 0 ||
            json_get_str(&so, "key_id", key_id, sizeof(key_id), 1, err) < 0) {
            plat_free(man);
            if (!err->code[0]) mcp_err_set(err, "INVALID_ARGUMENT", "package signature object is invalid", 0, "not_applied");
            return -1;
        }
        if (strcmp(alg, "HMAC-SHA256") != 0 || strcmp(key_id, "grant") != 0) {
            plat_free(man);
            mcp_err_set(err, "UNSUPPORTED", "only HMAC-SHA256 packages signed with the enrolled grant key are accepted", 0, "not_applied");
            return -1;
        }
    }
    {
        uint32_t declared = 0;
        if (parse_u32_digits(total_s, &declared) < 0 || declared != pay_len) {
            plat_free(man);
            mcp_err_set(err, "CONFLICT", "manifest.total_bytes must equal the payload length", 0, "not_applied");
            return -1;
        }
    }
    if (!files || files->type != JV_ARR || parse_files(files->raw, files->rawlen, kind, pay_len, err) < 0) {
        plat_free(man);
        if (!err->code[0]) mcp_err_set(err, "INVALID_ARGUMENT", "manifest.files is required", 0, "not_applied");
        return -1;
    }
    plat_free(man);
    strncpy(upd_kind, kind, sizeof(upd_kind) - 1);
    strncpy(upd_to_build, to_build, sizeof(upd_to_build) - 1);
    upd_payload_off = UPD_HDR + 4 + man_len + 4;
    upd_payload_len = pay_len;
    strcpy(upd_made, made);
    for (i = 0; i < upd_nfiles; i++) {
        char hex[65];
        sha256_hex(pkg + upd_payload_off + upd_files[i].off, upd_files[i].size, hex);
        if (strcmp(hex, upd_files[i].sha) != 0) {
            mcp_err_set(err, "CONFLICT", "package file hash mismatch", 0, "not_applied");
            return -1;
        }
    }
    return 0;
}

static void plan_digest(char out[65])
{
    sha256_ctx ctx;
    uint8_t digest[32];
    int i;
    sha256_init(&ctx);
    sha256_update(&ctx, (const uint8_t *)mcp_update_id, (uint32_t)strlen(mcp_update_id));
    sha256_update(&ctx, (const uint8_t *)"|", 1);
    sha256_update(&ctx, (const uint8_t *)upd_kind, (uint32_t)strlen(upd_kind));
    sha256_update(&ctx, (const uint8_t *)"|", 1);
    sha256_update(&ctx, (const uint8_t *)upd_to_build, (uint32_t)strlen(upd_to_build));
    for (i = 0; i < upd_nfiles; i++) {
        sha256_update(&ctx, (const uint8_t *)"|", 1);
        sha256_update(&ctx, (const uint8_t *)upd_files[i].path, (uint32_t)strlen(upd_files[i].path));
        sha256_update(&ctx, (const uint8_t *)":", 1);
        sha256_update(&ctx, (const uint8_t *)upd_files[i].sha, (uint32_t)strlen(upd_files[i].sha));
    }
    sha256_final(&ctx, digest);
    hex_of(digest, out);
}

static int rawusb_ready(mcp_err *err)
{
    if (plat_rawusb_ready()) return 0;
    mcp_err_set(err, "UNSUPPORTED", "rawusb.mo is not loaded, or is too old to install files for MCP", 0, "not_applied");
    return -1;
}

/* Checks the approved package again in memory. The caller installs from these bytes. */
static uint8_t *take_package(const jobject *args, int probe, mcp_err *err)
{
    char digest[65], plan[65], uid[MCP_ID_MAX];
    uint8_t *pkg;
    mcp_handle *h;
    if (json_get_str(args, "update_id", uid, sizeof(uid), 1, err) < 0) return NULL;
    if (json_get_str(args, "plan_digest", digest, sizeof(digest), 1, err) < 0) return NULL;
    if (strcmp(uid, mcp_update_id) != 0) {
        mcp_err_set(err, "NOT_FOUND", "update id not found", 0, "not_applied");
        return NULL;
    }
    h = update_handle();
    if (!mcp_update_used || !h || strcmp(mcp_update_state, "VERIFIED") != 0) {
        mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "update is not verified", 0, "not_applied");
        return NULL;
    }
    if ((strcmp(upd_kind, "probe") == 0) != probe) {
        mcp_err_set(err, "INVALID_ARGUMENT", "use ml_probe_load for a probe and ml_update_commit for an install", 0, "not_applied");
        return NULL;
    }
    if (strcmp(digest, mcp_update_plan) != 0) {
        mcp_err_set(err, "CONFLICT", "plan digest mismatch", 0, "not_applied");
        return NULL;
    }
    if (rawusb_ready(err) < 0 || power_and_idle(err) < 0) return NULL;
    pkg = load_package(h->stage_path, h->received, err);
    if (!pkg) return NULL;
    if (parse_package(pkg, h->received, upd_kind, err) == 0) {
        plan_digest(plan);
        if (strcmp(plan, mcp_update_plan) == 0) return pkg;
        mcp_err_set(err, "CONFLICT", "package changed after it was verified", 0, "not_applied");
    }
    plat_free(pkg);
    strncpy(mcp_update_state, "STAGING", sizeof(mcp_update_state) - 1);
    return NULL;
}

/* Turns the verified payload into rawusb records in place and hands them over.
 * Returns 1 when every file was accepted. */
static int apply_package(uint8_t *pkg)
{
    uint8_t *base = pkg + upd_payload_off;
    uint32_t end = upd_payload_len + (uint32_t)upd_nfiles * UPD_REC;
    int i, core = strcmp(upd_files[upd_nfiles - 1].path, UPD_CORE) == 0;
    strcpy(upd_last_ms, upd_made);
    for (i = upd_nfiles - 1; i >= 0; i--) {
        const upd_file *f = &upd_files[i];
        uint8_t *rec = base + f->off + (uint32_t)i * UPD_REC;
        uint32_t len = f->size + UPD_REC - 4, crc;
        char name[9] = {0};
        int n;
        memmove(rec + UPD_REC, base + f->off, f->size);
        if (strcmp(f->path, UPD_CORE) == 0) memcpy(name, "@boot", 5);
        else if (strcmp(f->path, UPD_SYMBOLS) == 0) memcpy(name, "@symbols", 8);
        else for (n = 0; n < 8 && f->path[11 + n] != '.'; n++)
            name[n] = (char)(f->path[11 + n] >= 'A' && f->path[11 + n] <= 'Z' ? f->path[11 + n] + 32 : f->path[11 + n]);
        crc = plat_rawusb_crc(rec + UPD_REC, f->size);
        memcpy(rec, &len, 4);
        memcpy(rec + 4, name, 9);
        memcpy(rec + 13, &crc, 4);
    }
    if (core) return plat_rawusb_apply(base, end, RAWUSB_UPDATE);
    for (i = 0; i < upd_nfiles; i++) {
        const upd_file *f = &upd_files[i];
        if (!plat_rawusb_apply(base + f->off + (uint32_t)i * UPD_REC + 4, f->size + UPD_REC - 4,
                               strcmp(upd_kind, "probe") == 0 ? RAWUSB_RELOAD_PROBE : RAWUSB_UPLOAD))
            return 0;
    }
    return 1;
}

int mcp_svc_update(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strcmp(name, "ml_core_info") == 0) {
        char model[32], serial[32], fw[32], mlver[48], build[48], boot[32];
        plat_identity(model, sizeof(model), serial, sizeof(serial), fw, sizeof(fw),
                      mlver, sizeof(mlver), build, sizeof(build), boot, sizeof(boot));
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"running_build\":");
        mcp_put_json_str(r, build);
        mcp_puts(r, ",\"ml_version\":");
        mcp_put_json_str(r, mlver);
        mcp_puts(r, ",\"card_build\":null,\"abi\":\"module-8\",\"config_schema\":1,\"update_status\":");
        mcp_put_json_str(r, mcp_update_used ? mcp_update_state : "idle");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_modules_list") == 0) {
        int i, n = plat_module_count();
        int start = 0, emitted = 0, limit = 16;
        int32_t want = 16;
        char cursor[32];
        if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        if (json_get_i32(args, "limit", &want, 0, err) < 0) return -1;
        {
            uint32_t start_u = 0;
            if (mcp_cursor_u32(cursor, (uint32_t)n, &start_u, err) < 0) return -1;
            start = (int)start_u;
        }
        if (want > 0 && want <= 32) limit = want;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"modules\":[");
        for (i = start; i < n && emitted < limit; i++) {
            char nm[16];
            int en = 0, loaded = 0;
            plat_module_desc(i, nm, sizeof(nm), &en, &loaded);
            if (emitted) mcp_putc(r, ',');
            emitted++;
            mcp_puts(r, "{\"id\":");
            mcp_put_json_str(r, nm);
            mcp_puts(r, ",\"enabled\":");
            if (en < 0) mcp_puts(r, "null"); else mcp_puts(r, en ? "true" : "false");
            mcp_puts(r, ",\"loaded\":");
            if (loaded < 0) mcp_puts(r, "null"); else mcp_puts(r, loaded ? "true" : "false");
            mcp_putc(r, '}');
        }
        mcp_puts(r, "],\"next_cursor\":");
        if (start + emitted < n) {
            char cbuf[16];
            mcp_out co;
            mcp_out_init(&co, cbuf, sizeof(cbuf));
            mcp_put_i32(&co, start + emitted);
            mcp_put_json_str(r, cbuf);
        } else mcp_puts(r, "null");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_module_enable") == 0 || strcmp(name, "ml_module_disable") == 0) {
        char id[16], apply[16];
        int enable = strcmp(name, "ml_module_enable") == 0;
        if (json_get_str(args, "module_id", id, sizeof(id), 1, err) < 0) return -1;
        if (json_get_str(args, "apply", apply, sizeof(apply), 0, err) < 0) return -1;
        /* Same guard as ml_module_remove: disabling this module from USB
         * would drop the USB service on the next boot. */
        if (!enable && strcmp(id, "mcpusb") == 0) {
            mcp_err_set(err, "PERMISSION_DENIED", "cannot disable the active MCP module", 0, "not_applied");
            return -1;
        }
        if (apply[0] && strcmp(apply, "live") == 0) {
            mcp_err_set(err, "UNSUPPORTED", "live module load/unload is not proven safe", 0, "not_applied");
            return -1;
        }
        if (plat_module_set_enabled(id, enable) < 0) {
            mcp_err_set(err, "UNSUPPORTED", "module enable state cannot be changed safely", 0, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"pending\":true,\"effective\":false,\"apply\":\"next_boot\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_module_remove") == 0) {
        int dry = 1;
        char id[16];
        if (json_get_bool(args, "dry_run", &dry, 0, 1, err) < 0) return -1;
        if (json_get_str(args, "module_id", id, sizeof(id), 1, err) < 0) return -1;
        if (strcmp(id, "mcpusb") == 0) {
            mcp_err_set(err, "PERMISSION_DENIED", "cannot remove the active MCP module", 0, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"dry_run\":");
        mcp_puts(r, dry ? "true" : "false");
        mcp_puts(r, ",\"plan\":[\"disable next boot\",\"remove after disabled\"]}");
        mcp_write_ok_suffix(r);
        if (!dry) {
            mcp_err_set(err, "UNSUPPORTED", "module removal requires a disabled module and spare-card validation", 0, "not_applied");
            return -1;
        }
        return 0;
    }
    if (strcmp(name, "ml_update_begin") == 0) {
        mcp_handle *h;
        const jfield *man = json_get(args, "manifest");
        char kind[12];
        uint32_t expect = 0;
        char drive;
        char tag[16];
        mcp_out to;
        if (json_get_str(args, "kind", kind, sizeof(kind), 1, err) < 0) return -1;
        if (strcmp(kind, "core") && strcmp(kind, "module") && strcmp(kind, "bundle") && strcmp(kind, "probe")) {
            mcp_err_set(err, "INVALID_ARGUMENT", "kind must be core, module, bundle or probe", 0, "not_applied");
            return -1;
        }
        if (mcp_update_used && durable_state(mcp_update_state) &&
            strcmp(mcp_update_state, "ROLLED_BACK") != 0 &&
            strcmp(mcp_update_state, "BOOT_CONFIRMED") != 0) {
            mcp_err_set(err, "CONFLICT", "an installed update is still pending", 0, "not_applied");
            return -1;
        }
        if (!man || man->type != JV_OBJ) {
            mcp_err_set(err, "INVALID_ARGUMENT", "manifest object is required", 0, "not_applied");
            return -1;
        }
        {
            jobject man_obj;
            mcp_err perr;
            char total[24];
            int fi, di, overflow = 0;
            memset(&perr, 0, sizeof(perr));
            if (!man->raw || man->rawlen <= 0 ||
                json_parse_object(man->raw, man->rawlen, &man_obj, &perr) < 0) {
                mcp_err_set(err, "INVALID_ARGUMENT", "manifest is not a valid object", 0, "not_applied");
                return -1;
            }
            for (fi = 0; fi < man_obj.n; fi++) {
                if (strcmp(man_obj.f[fi].key, "total_bytes") != 0) {
                    mcp_err_set(err, "INVALID_ARGUMENT", "unknown manifest field", 0, "not_applied");
                    return -1;
                }
            }
            if (!json_get(&man_obj, "total_bytes")) {
                mcp_err_set(err, "INVALID_ARGUMENT", "manifest.total_bytes is required", 0, "not_applied");
                return -1;
            }
            if (json_get_str(&man_obj, "total_bytes", total, sizeof(total), 1, err) < 0) return -1;
            if (!total[0]) {
                mcp_err_set(err, "INVALID_ARGUMENT", "manifest.total_bytes must be all digits", 0, "not_applied");
                return -1;
            }
            for (di = 0; total[di]; di++) {
                uint32_t digit;
                if (total[di] < '0' || total[di] > '9') {
                    mcp_err_set(err, "INVALID_ARGUMENT", "manifest.total_bytes must be all digits", 0, "not_applied");
                    return -1;
                }
                digit = (uint32_t)(total[di] - '0');
                if (expect > 429496729u || (expect == 429496729u && digit > 5)) overflow = 1;
                else expect = expect * 10u + digit;
            }
            if (overflow) {
                mcp_err_set(err, "OUT_OF_RANGE", "update size does not fit", 0, "not_applied");
                return -1;
            }
        }
        if (expect == 0 || expect > MCP_FILE_STAGE_MAX) {
            mcp_err_set(err, expect == 0 ? "OUT_OF_RANGE" : "QUOTA_EXCEEDED",
                        expect == 0 ? "update size must be greater than zero" : "update staging exceeds limit",
                        0, "not_applied");
            return -1;
        }
        if (mcp_update_used) {
            release_update_handles();
            if (strcmp(mcp_update_state, "STAGING") == 0 || strcmp(mcp_update_state, "VERIFIED") == 0)
                strncpy(mcp_update_state, "ABORTED", sizeof(mcp_update_state) - 1);
            mcp_update_used = 0;
            mcp_update_bytes = 0;
        }
        drive = mcp_ml_drive();
        vol_of(drive, upd_vol, (int)sizeof(upd_vol));
        if (ensure_dir(drive, "/MCPSTG") < 0 || ensure_dir(drive, "/MCPUPD") < 0) {
            mcp_err_set(err, "IO_ERROR", "update staging directory create failed", 0, "not_applied");
            return -1;
        }
        mcp_update_used = 1;
        mcp_id_from_u32(mcp_update_id, "upd-", mcp_alloc_id(), 1);
        mcp_out_init(&to, tag, (int)sizeof(tag));
        mcp_putc(&to, 'U');
        mcp_puts(&to, mcp_update_id + 4);
        join_dir(drive, "/MCPSTG/", upd_stage, (int)sizeof(upd_stage));
        {
            int n = (int)strlen(upd_stage);
            int t;
            for (t = 0; tag[t] && n + 1 < (int)sizeof(upd_stage); t++) upd_stage[n++] = tag[t];
            upd_stage[n] = 0;
        }
        if (plat_fs_exists(upd_stage)) plat_fs_remove(upd_stage);
        if (plat_fs_create(upd_stage, 1) < 0) {
            mcp_update_used = 0;
            mcp_err_set(err, "IO_ERROR", "update staging file create failed", 0, "not_applied");
            return -1;
        }
        h = mcp_handle_alloc(2);
        if (!h) {
            plat_fs_remove(upd_stage);
            mcp_update_used = 0;
            mcp_err_set(err, "QUOTA_EXCEEDED", "no free handles or transfer memory", 1, "not_applied");
            return -1;
        }
        h->size = expect;
        h->offset = expect;
        strncpy(h->mode, "update", sizeof(h->mode) - 1);
        strncpy(h->stage_path, upd_stage, sizeof(h->stage_path) - 1);
        strncpy(h->volume, upd_vol, sizeof(h->volume) - 1);
        strncpy(upd_kind, kind, sizeof(upd_kind) - 1);
        {
            int pi;
            for (pi = 0; pi < (int)sizeof(h->path) - 1 && pi < MCP_ID_MAX - 1 && mcp_update_id[pi]; pi++)
                h->path[pi] = mcp_update_id[pi];
            h->path[pi] = 0;
        }
        strncpy(mcp_update_state, "STAGING", sizeof(mcp_update_state) - 1);
        mcp_update_bytes = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"update_id\":");
        mcp_put_json_str(r, mcp_update_id);
        mcp_puts(r, ",\"bulk_handle\":");
        mcp_put_u32(r, h->id);
        mcp_puts(r, ",\"upload_id\":");
        {
            char uid[MCP_ID_MAX];
            mcp_id_from_u32(uid, "up-", h->id, h->generation);
            mcp_put_json_str(r, uid);
        }
        mcp_puts(r, ",\"expected_size\":");
        mcp_put_u64s(r, h->size);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_update_status") == 0) {
        char id[MCP_ID_MAX];
        if (json_get_str(args, "update_id", id, sizeof(id), 0, err) < 0) return -1;
        if (!mcp_update_used) mcp_update_load();
        if (id[0] && mcp_update_used && strcmp(id, mcp_update_id) != 0) {
            mcp_err_set(err, "NOT_FOUND", "update id not found", 0, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"state\":");
        mcp_put_json_str(r, mcp_update_used ? mcp_update_state : "idle");
        mcp_puts(r, ",\"received\":");
        mcp_put_u32(r, mcp_update_bytes);
        mcp_puts(r, ",\"verified\":");
        mcp_puts(r, mcp_update_used && verified_state(mcp_update_state) ? "true" : "false");
        mcp_puts(r, ",\"recovery\":");
        mcp_puts(r, mcp_update_used && strcmp(mcp_update_state, "RECOVERY_REQUIRED") == 0 ? "true" : "false");
        mcp_puts(r, ",\"files\":[");
        if (mcp_update_used && strcmp(mcp_update_state, "RECOVERY_REQUIRED") == 0) {
            int i;
            for (i = 0; i < upd_nfiles; i++) {
                if (i) mcp_putc(r, ',');
                mcp_puts(r, "{\"path\":");
                mcp_put_json_str(r, upd_files[i].path);
                mcp_puts(r, ",\"on_card\":");
                mcp_put_json_str(r, on_card(&upd_files[i]));
                mcp_putc(r, '}');
            }
        }
        mcp_puts(r, "]}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_update_verify") == 0) {
        char job[MCP_ID_MAX];
        char uid[MCP_ID_MAX];
        mcp_handle *h;
        uint32_t size = 0;
        int is_dir = 0;
        if (json_get_str(args, "update_id", uid, sizeof(uid), 1, err) < 0) return -1;
        if (!mcp_update_used || strcmp(uid, mcp_update_id) != 0) {
            mcp_err_set(err, "NOT_FOUND", "no staged update", 0, "not_applied");
            return -1;
        }
        h = update_handle();
        if (!h || h->received == 0) {
            strncpy(mcp_update_state, "STAGING", sizeof(mcp_update_state) - 1);
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "update payload has not been received", 0, "not_applied");
            return -1;
        }
        if (h->received != h->size) {
            strncpy(mcp_update_state, "STAGING", sizeof(mcp_update_state) - 1);
            mcp_err_set(err, "CONFLICT", "update payload is incomplete", 0, "not_applied");
            return -1;
        }
        if (!h->stage_path[0] || plat_fs_probe(h->stage_path, &is_dir, &size) < 0 || is_dir || size != h->received) {
            strncpy(mcp_update_state, "STAGING", sizeof(mcp_update_state) - 1);
            mcp_err_set(err, "CONFLICT", "update payload is incomplete", 0, "not_applied");
            return -1;
        }
        if (rawusb_ready(err) < 0 || power_and_idle(err) < 0) return -1;
        {
            uint8_t *pkg = load_package(h->stage_path, h->received, err);
            int bad;
            if (!pkg) return -1;
            bad = parse_package(pkg, h->received, upd_kind, err);
            plat_free(pkg);
            if (bad < 0) {
                strncpy(mcp_update_state, "STAGING", sizeof(mcp_update_state) - 1);
                return -1;
            }
        }
        native_targets(h->stage_path[0]);
        if (space_ok(upd_payload_len, err) < 0) {
            strncpy(mcp_update_state, "STAGING", sizeof(mcp_update_state) - 1);
            return -1;
        }
        strncpy(mcp_update_state, "VERIFIED", sizeof(mcp_update_state) - 1);
        plan_digest(mcp_update_plan);
        if (mcp_job_create("succeeded", mcp_update_plan, job) < 0) job[0] = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"plan_digest\":");
        mcp_put_json_str(r, mcp_update_plan);
        mcp_puts(r, ",\"signature\":\"HMAC-SHA256\",\"trust\":\"enrolled grant key; Ed25519 is not verified on camera\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_update_commit") == 0) {
        char drive;
        uint8_t *pkg;
        int i, ok;
        pkg = take_package(args, 0, err);
        if (!pkg) return -1;
        drive = mcp_ml_drive();
        native_targets(drive);
        ok = space_ok(upd_payload_len, err) == 0;
        strncpy(upd_boot, mcp_boot_id, sizeof(upd_boot) - 1);
        /* The journal knows every previous file before rawusb touches one. */
        for (i = 0; ok && i < upd_nfiles; i++) {
            uint32_t size = 0;
            int is_dir = 0;
            upd_files[i].had_old = plat_fs_exists(upd_files[i].native) ? 1 : 0;
            if (upd_files[i].had_old &&
                (plat_fs_probe(upd_files[i].native, &is_dir, &size) < 0 || is_dir ||
                 hash_range(upd_files[i].native, 0, size, upd_files[i].oldsha) < 0)) {
                mcp_err_set(err, "IO_ERROR", "the installed file could not be read", 0, "not_applied");
                ok = 0;
            }
        }
        if (ok && journal_write(drive, "COMMITTING") < 0) {
            mcp_err_set(err, "IO_ERROR", "update journal write failed", 1, "not_applied");
            ok = 0;
        }
        if (!ok) {
            plat_free(pkg);
            return -1;
        }
        upd_journal_bad = 0;
        strncpy(mcp_update_state, "COMMITTING", sizeof(mcp_update_state) - 1);
        ok = apply_package(pkg);
        plat_free(pkg);
        for (i = 0; ok && i < upd_nfiles; i++) {
            char hex[65];
            ok = hash_range(upd_files[i].native, 0, upd_files[i].size, hex) == 0 &&
                 strcmp(hex, upd_files[i].sha) == 0;
        }
        if (!ok) {
            /* Every file is compared with its hash from before the update. */
            if (restore_backups(drive) < 0) {
                strncpy(mcp_update_state, "RECOVERY_REQUIRED", sizeof(mcp_update_state) - 1);
                mcp_err_set(err, "RECOVERY_REQUIRED", "install failed and the card is mixed. Do not restart. ml_update_status names each file", 0, "unknown");
            } else {
                strncpy(mcp_update_state, "ROLLED_BACK", sizeof(mcp_update_state) - 1);
                mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "rawusb refused or undid the install. The previous files are on the card. Make a new package to try again", 1, "not_applied");
            }
            journal_write(drive, mcp_update_state);
            release_update_handles();
            return -1;
        }
        strncpy(mcp_update_state, "INSTALLED_PENDING_BOOT", sizeof(mcp_update_state) - 1);
        if (journal_write(drive, mcp_update_state) < 0) {
            strncpy(mcp_update_state, "RECOVERY_REQUIRED", sizeof(mcp_update_state) - 1);
            mcp_err_set(err, "RECOVERY_REQUIRED", "the new files are installed but the journal was not updated. The next start puts the previous files back", 0, "unknown");
            return -1;
        }
        release_update_handles();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"installed\":true,\"reboot_required\":true,\"state\":\"INSTALLED_PENDING_BOOT\",\"running_build_unchanged\":true}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_probe_load") == 0) {
        uint8_t *pkg = take_package(args, 1, err);
        int ok;
        if (!pkg) return -1;
        ok = apply_package(pkg);
        plat_free(pkg);
        release_update_handles();
        mcp_update_used = 0;
        mcp_update_bytes = 0;
        if (!ok) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "rawusb did not load the probe. It is busy, the probe is invalid, or the previous probe still holds a buffer or hook", 1, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"loaded\":true,\"until\":\"restart\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_update_abort") == 0) {
        char uid[MCP_ID_MAX];
        if (json_get_str(args, "update_id", uid, sizeof(uid), 1, err) < 0) return -1;
        if (!mcp_update_used || strcmp(uid, mcp_update_id) != 0) {
            mcp_err_set(err, "NOT_FOUND", "no staged update", 0, "not_applied");
            return -1;
        }
        if (strcmp(mcp_update_state, "COMMITTING") == 0 || strcmp(mcp_update_state, "PREPARED") == 0 ||
            strcmp(mcp_update_state, "INSTALLED_PENDING_BOOT") == 0) {
            mcp_err_set(err, "RECOVERY_REQUIRED", "commit passed the safe abort boundary", 0, "unknown");
            return -1;
        }
        release_update_handles();
        mcp_update_used = 0;
        mcp_update_bytes = 0;
        strncpy(mcp_update_state, "ABORTED", sizeof(mcp_update_state) - 1);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"aborted\":true}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_update_rollback") == 0) {
        int dry = 1;
        char uid[MCP_ID_MAX];
        char drive;
        if (json_get_bool(args, "dry_run", &dry, 0, 1, err) < 0) return -1;
        if (json_get_str(args, "update_id", uid, sizeof(uid), 0, err) < 0) return -1;
        if (!mcp_update_used) mcp_update_load();
        if (uid[0] && mcp_update_used && strcmp(uid, mcp_update_id) != 0) {
            mcp_err_set(err, "NOT_FOUND", "update id not found", 0, "not_applied");
            return -1;
        }
        if (dry) {
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"dry_run\":true,\"applied\":false,\"reboot_required\":false,\"recovery\":\"restore backup with a card reader if USB rollback is unavailable\"}");
            mcp_write_ok_suffix(r);
            return 0;
        }
        if (upd_journal_bad) {
            mcp_err_set(err, "RECOVERY_REQUIRED", "update journal could not be loaded", 0, "unknown");
            return -1;
        }
        if (!mcp_update_used || (!durable_state(mcp_update_state) && strcmp(mcp_update_state, "VERIFIED") != 0)) {
            mcp_err_set(err, "NOT_FOUND", "no installed update to roll back", 0, "not_applied");
            return -1;
        }
        if (strcmp(mcp_update_state, "VERIFIED") == 0 || strcmp(mcp_update_state, "STAGING") == 0) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "nothing has been installed", 0, "not_applied");
            return -1;
        }
        drive = journal_drive();
        if (!drive) drive = mcp_ml_drive();
        {
            char prev[32];
            strncpy(prev, mcp_update_state, sizeof(prev) - 1);
            prev[sizeof(prev) - 1] = 0;
            strncpy(mcp_update_state, "ROLLING_BACK", sizeof(mcp_update_state) - 1);
            if (journal_write(drive, mcp_update_state) < 0) {
                strncpy(mcp_update_state, prev, sizeof(mcp_update_state) - 1);
                mcp_update_state[sizeof(mcp_update_state) - 1] = 0;
                mcp_err_set(err, "IO_ERROR", "rollback journal failed", 1, "not_applied");
                return -1;
            }
        }
        if (restore_backups(drive) < 0) {
            strncpy(mcp_update_state, "RECOVERY_REQUIRED", sizeof(mcp_update_state) - 1);
            journal_write(drive, mcp_update_state);
            mcp_err_set(err, "RECOVERY_REQUIRED", "rollback could not restore every backup", 0, "unknown");
            return -1;
        }
        strncpy(mcp_update_state, "ROLLED_BACK", sizeof(mcp_update_state) - 1);
        if (journal_write(drive, mcp_update_state) < 0) {
            strncpy(mcp_update_state, "RECOVERY_REQUIRED", sizeof(mcp_update_state) - 1);
            mcp_err_set(err, "RECOVERY_REQUIRED", "rollback restored files but journal update failed", 0, "unknown");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"dry_run\":false,\"applied\":true,\"reboot_required\":true,\"state\":\"ROLLED_BACK\",\"recovery\":\"restart to run the restored build\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_update_confirm_boot") == 0) {
        char expected[129];
        char uid[MCP_ID_MAX];
        char model[32], serial[32], fw[32], mlver[48], build[48], boot[32];
        char drive;
        if (json_get_str(args, "update_id", uid, sizeof(uid), 1, err) < 0) return -1;
        if (!mcp_update_used) mcp_update_load();
        if (mcp_update_used && uid[0] && strcmp(uid, mcp_update_id) != 0) {
            mcp_err_set(err, "NOT_FOUND", "update id not found", 0, "not_applied");
            return -1;
        }
        if (json_get_str(args, "expected_build_id", expected, sizeof(expected), 1, err) < 0) return -1;
        plat_identity(model, sizeof(model), serial, sizeof(serial), fw, sizeof(fw),
                      mlver, sizeof(mlver), build, sizeof(build), boot, sizeof(boot));
        trim_id(build);
        trim_id(expected);
        if (strcmp(expected, build) != 0) {
            mcp_err_set(err, "CONFLICT", "expected_build_id does not match running build", 0, "not_applied");
            return -1;
        }
        if (strcmp(mcp_update_state, "INSTALLED_PENDING_BOOT") != 0) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "no pending boot to confirm", 0, "not_applied");
            return -1;
        }
        if (!upd_boot[0] || !mcp_boot_id[0] || strcmp(upd_boot, mcp_boot_id) == 0) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "boot confirmation requires a restart after commit", 0, "not_applied");
            return -1;
        }
        if (upd_to_build[0] && strcmp(upd_kind, "module") != 0 && strcmp(upd_to_build, build) != 0) {
            mcp_err_set(err, "CONFLICT", "running build does not match the installed package", 0, "not_applied");
            return -1;
        }
        drive = journal_drive();
        if (!drive || journal_write(drive, "BOOT_CONFIRMED") < 0) {
            mcp_err_set(err, "IO_ERROR", "boot confirmation journal failed", 1, "not_applied");
            return -1;
        }
        strncpy(mcp_update_state, "BOOT_CONFIRMED", sizeof(mcp_update_state) - 1);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"confirmed\":true}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown update tool", 0, "not_applied");
    return -1;
}
