#include "mcp_priv.h"

static void journal_dir(char drive, char *out)
{
    out[0] = drive;
    out[1] = ':';
    memcpy(out + 2, "/MCPJRN", 8);
}

static void journal_clear_path(const char *recpath)
{
    if (recpath && recpath[0]) plat_fs_remove(recpath);
}

static int journal_nul(const char *raw, int got, int from)
{
    int i;
    for (i = from; i < got; i++) if (!raw[i]) return i;
    return -1;
}

static void journal_apply(const char *journal, char drive, int legacy)
{
    char raw[400];
    char target[176];
    char bak[176];
    uint32_t got = 0, size = 0, mtime = 0, attr = 0;
    int is_dir = 0;
    int i, n = 0, b = 0, end1, end2;
    if (plat_fs_stat(journal, &is_dir, &size, &mtime, &attr) < 0 || is_dir) return;
    if (size == 0 || size >= sizeof(raw)) return;
    memset(raw, 0, sizeof(raw));
    if (plat_fs_read(journal, 0, (uint8_t *)raw, size, &got) < 0 || got == 0) return;
    end1 = journal_nul(raw, (int)got, 0);
    if (end1 <= 0) return;
    for (i = 0; i < end1 && n < (int)sizeof(target) - 1; i++) target[n++] = raw[i];
    target[n] = 0;
    end2 = journal_nul(raw, (int)got, end1 + 1);
    if (end2 >= 0) {
        for (i = end1 + 1; i < end2 && b < (int)sizeof(bak) - 1; i++) bak[b++] = raw[i];
    }
    bak[b] = 0;
    if (!bak[0]) {
        if (!legacy || end2 >= 0) return;
        bak[0] = drive;
        bak[1] = ':';
        memcpy(bak + 2, "/MCPSTG/BAK", 12);
    }
    if (!(target[0] == drive && target[1] == ':')) return;
    {
        char logical[MCP_PATH_MAX];
        char norm[MCP_PATH_MAX];
        mcp_err nerr;
        int n = 0;
        memset(&nerr, 0, sizeof(nerr));
        if (target[2] != '/') return;
        while (target[2 + n] && n + 1 < MCP_PATH_MAX) {
            logical[n] = target[2 + n];
            n++;
        }
        logical[n] = 0;
        if (mcp_path_normalize("sd", logical, norm, sizeof(norm), &nerr) < 0) return;
        if (mcp_path_protected(norm)) return;
    }
    /* Backup must be this volume's staging tree, never a protected path rename. */
    if (!(bak[0] == drive && bak[1] == ':' &&
          (strncmp(bak + 2, "/MCPSTG/", 8) == 0 || strcmp(bak + 2, "/MCPSTG") == 0)))
        return;
    if (!plat_fs_exists(target)) {
        if (!plat_fs_exists(bak)) return;
        if (plat_fs_rename(bak, target) < 0) return;
        plat_fs_remove(journal);
        return;
    }
    if (plat_fs_exists(bak)) {
        /* Both target and backup remain: keep the journal for reconciliation. */
        return;
    }
    plat_fs_remove(journal);
}

static int journal_store(char drive, const char *target, const char *bak, char *recpath, int cap)
{
    char dir[16];
    char tag[16];
    char rec[400];
    mcp_out o;
    int is_dir = 0;
    uint32_t size = 0, mtime = 0, attr = 0;
    int n = 0, i, p = 0, k = 0;
    if (!recpath || cap < 24) return -1;
    recpath[0] = 0;
    journal_dir(drive, dir);
    if (plat_fs_stat(dir, &is_dir, &size, &mtime, &attr) == 0) {
        if (!is_dir) return -1;
    } else if (plat_fs_mkdir(dir) < 0) return -1;
    mcp_out_init(&o, tag, sizeof(tag));
    mcp_putc(&o, 'J');
    mcp_put_u32(&o, mcp_alloc_id());
    while (dir[p] && p + 1 < cap) { recpath[p] = dir[p]; p++; }
    if (p + 1 < cap) recpath[p++] = '/';
    while (tag[k] && p + 1 < cap) recpath[p++] = tag[k++];
    recpath[p] = 0;
    memset(rec, 0, sizeof(rec));
    for (i = 0; target[i] && n < 175; i++) rec[n++] = target[i];
    rec[n++] = 0;
    for (i = 0; bak && bak[i] && n < 360; i++) rec[n++] = bak[i];
    rec[n++] = 0;
    if (plat_fs_write_all(recpath, (const uint8_t *)rec, (uint32_t)n) < 0) {
        recpath[0] = 0;
        return -1;
    }
    return 0;
}

void mcp_fs_recover(void)
{
    const char *drives[2] = {"A", "B"};
    int di;
    for (di = 0; di < 2; di++) {
        char dir[16];
        int is_dir = 0;
        uint32_t size = 0, mtime = 0, attr = 0;
        journal_dir(drives[di][0], dir);
        if (plat_fs_stat(dir, &is_dir, &size, &mtime, &attr) < 0) continue;
        if (!is_dir) {
            journal_apply(dir, drives[di][0], 1);
            continue;
        }
        {
            int skips = 0;
            int steps = 0;
            while (steps < 128 && skips < 128) {
                char name[64];
                char child[96];
                int child_dir = 0;
                uint32_t csz = 0, cmt = 0;
                int p = 0, k = 0;
                int lrc = plat_fs_list(dir, skips, name, (int)sizeof(name), &child_dir, &csz, &cmt);
                if (lrc < 0) { skips++; steps++; continue; }
                if (lrc == 0) break;
                steps++;
                if (child_dir || !name[0] || name[0] == '.') { skips++; continue; }
                while (dir[p] && p + 1 < (int)sizeof(child)) { child[p] = dir[p]; p++; }
                if (p + 1 < (int)sizeof(child)) child[p++] = '/';
                while (name[k] && p + 1 < (int)sizeof(child)) child[p++] = name[k++];
                child[p] = 0;
                journal_apply(child, drives[di][0], 0);
                if (plat_fs_exists(child)) skips++;
            }
        }
    }
}

/* At load no handle can own a staging file, so leftover uploads (U*) and
 * replace temporaries (T*) are orphans. Backups (B*) may hold the only copy
 * of user data and are kept. */
static int del_join(char *out, int cap, const char *base, const char *name);

void mcp_fs_sweep_staging(void)
{
    const char *drives = "AB";
    int di;
    for (di = 0; drives[di]; di++) {
        char dir[16];
        int skips = 0, steps = 0;
        dir[0] = drives[di];
        dir[1] = ':';
        memcpy(dir + 2, "/MCPSTG", 8);
        if (!plat_fs_exists(dir)) continue;
        while (steps < 256 && skips < 256) {
            char name[64];
            char child[96];
            int child_dir = 0;
            uint32_t csz = 0, cmt = 0;
            int lrc = plat_fs_list(dir, skips, name, (int)sizeof(name), &child_dir, &csz, &cmt);
            steps++;
            if (lrc < 0) { skips++; continue; }
            if (lrc == 0) break;
            if (child_dir || (name[0] != 'U' && name[0] != 'u' && name[0] != 'T' && name[0] != 't') ||
                del_join(child, (int)sizeof(child), dir, name) < 0 ||
                plat_fs_remove(child) < 0 || plat_fs_exists(child))
                skips++;
        }
    }
}

/* FAT 8.3 names may be returned in mixed case by directory enumeration. */
static int grant_key_path(const char *logical)
{
    const char *expected = MCP_GRANT_KEY_PATH;
    while (*expected) {
        char c = *logical++;
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if (c != *expected++) return 0;
    }
    return *logical == 0;
}

int mcp_path_normalize(const char *volume, const char *path, char *out, int cap, mcp_err *err)
{
    int i, o = 0;
    if (!volume || (strcmp(volume, "sd") && strcmp(volume, "cf"))) {
        mcp_err_set(err, "INVALID_ARGUMENT", "volume must be sd or cf", 0, "not_applied");
        return -1;
    }
    if (!path || path[0] != '/') {
        mcp_err_set(err, "INVALID_ARGUMENT", "path must be absolute logical /...", 0, "not_applied");
        return -1;
    }
    if (strchr(path, '\\') || strstr(path, "..") || strchr(path, ':') || strchr(path, '~')) {
        mcp_err_set(err, "INVALID_ARGUMENT", "path traversal or drive prefix rejected", 0, "not_applied");
        return -1;
    }
    /* Not valid in FAT names; a wildcard could also match a protected entry.
     * strchr only: the 5D4 core does not export strpbrk to modules. */
    if (strchr(path, '*') || strchr(path, '?') || strchr(path, '"') ||
        strchr(path, '<') || strchr(path, '>') || strchr(path, '|')) {
        mcp_err_set(err, "INVALID_ARGUMENT", "wildcard or reserved character rejected", 0, "not_applied");
        return -1;
    }
    if (strstr(path, "/./") || (strlen(path) >= 2 && path[strlen(path) - 2] == '/' && path[strlen(path) - 1] == '.') ||
        strcmp(path, "/.") == 0 || strncmp(path, "./", 2) == 0) {
        mcp_err_set(err, "INVALID_ARGUMENT", "dot path segments rejected", 0, "not_applied");
        return -1;
    }
    for (i = 0; path[i]; i++) {
        unsigned char c = (unsigned char)path[i];
        if (c < 0x20 || c == 0x7f) {
            mcp_err_set(err, "INVALID_ARGUMENT", "invalid filename encoding", 0, "not_applied");
            return -1;
        }
    }
    if ((int)strlen(path) >= MCP_PATH_MAX) {
        mcp_err_set(err, "INVALID_ARGUMENT", "path too long", 0, "not_applied");
        return -1;
    }
    for (i = 0; path[i] && o + 1 < cap; i++) {
        char c = path[i];
        if (c == '/' && o > 0 && out[o-1] == '/') continue;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        out[o++] = c;
    }
    out[o] = 0;
    /* Shorten o too: the trailing space/dot test below must see the last
     * name character, or "/ML/MODULES./" would pass as "/ML/MODULES.". */
    if (o > 1 && out[o-1] == '/') out[--o] = 0;
    if (o > 0 && (out[o-1] == ' ' || out[o-1] == '.')) {
        mcp_err_set(err, "INVALID_ARGUMENT", "trailing space or dot rejected", 0, "not_applied");
        return -1;
    }
    {
        const char *base = strrchr(out, '/');
        base = base ? base + 1 : out;
        if (strcmp(base, "CON") == 0 || strcmp(base, "PRN") == 0 || strcmp(base, "AUX") == 0 || strcmp(base, "NUL") == 0 ||
            (strncmp(base, "COM", 3) == 0 && base[3] >= '1' && base[3] <= '9' && base[4] == 0) ||
            (strncmp(base, "LPT", 3) == 0 && base[3] >= '1' && base[3] <= '9' && base[4] == 0) ||
            strstr(base, "~")) {
            mcp_err_set(err, "INVALID_ARGUMENT", "reserved name rejected", 0, "not_applied");
            return -1;
        }
        {
            int si;
            for (si = 0; out[si]; si++) {
                if (out[si] == '/' && si > 0 && (out[si-1] == ' ' || out[si-1] == '.')) {
                    mcp_err_set(err, "INVALID_ARGUMENT", "trailing space or dot rejected", 0, "not_applied");
                    return -1;
                }
            }
        }
    }
    if (grant_key_path(out)) {
        mcp_err_set(err, "PERMISSION_DENIED", "private configuration", 0, "not_applied");
        return -1;
    }
    return 0;
}

int mcp_path_protected(const char *path)
{
    /* Ancestors of protected entries: renaming or deleting them would move or
     * remove /ML/MODULES, /ML/SETTINGS, /AUTOEXEC.BIN etc. without naming them. */
    if (strcmp(path, "/") == 0) return 1;
    if (strcmp(path, "/AUTOEXEC.BIN") == 0) return 1;
    if (strcmp(path, "/ML") == 0 || strncmp(path, "/ML/", 4) == 0) return 1;
    {
        size_t n = strlen(path);
        if (n >= 4 && strcmp(path + n - 4, ".FIR") == 0) return 1;
    }
    if (strcmp(path, "/MCPJRN") == 0 || strncmp(path, "/MCPJRN/", 8) == 0) return 1;
    if (strcmp(path, "/MCPSTG") == 0 || strncmp(path, "/MCPSTG/", 8) == 0) return 1;
    if (strcmp(path, "/MCPUPD") == 0 || strncmp(path, "/MCPUPD/", 8) == 0) return 1;
    return 0;
}

static void fs_list_path_tag(const char *volume, const char *logical, char out[9])
{
    char msg[MCP_PATH_MAX + 8];
    char hex[65];
    int n = 0;
    const char *p;
    msg[n++] = volume && volume[0] ? volume[0] : 's';
    msg[n++] = volume && volume[1] ? volume[1] : 'd';
    msg[n++] = '|';
    p = logical ? logical : "/";
    while (*p && n + 1 < (int)sizeof(msg)) msg[n++] = *p++;
    sha256_hex((const uint8_t *)msg, (uint32_t)n, hex);
    memcpy(out, hex, 8);
    out[8] = 0;
}

int mcp_path_to_native(const char *volume, const char *logical, char *out, int cap, mcp_err *err)
{
    char drive[3];
    int i, o = 0;
    drive[0] = plat_drive_letter(volume);
    drive[1] = ':';
    drive[2] = 0;
    if (cap < 8) {
        mcp_err_set(err, "INTERNAL", "path buffer too small", 0, "not_applied");
        return -1;
    }
    out[o++] = drive[0];
    out[o++] = ':';
    if (logical[0] == '/' && logical[1] == 0) {
        out[o++] = '/';
        out[o] = 0;
        return 0;
    }
    for (i = 0; logical[i] && o + 1 < cap; i++) out[o++] = logical[i];
    out[o] = 0;
    return 0;
}

/* plat_fs_read() and plat_fs_write_chunk() open, seek and close the file on
 * every call (with O_SYNC), so stream through a heap buffer this large and
 * fall back to the caller's small stack buffer only when the heap is short. */
#define FS_IO_CHUNK 16384u

static uint8_t *io_buf(uint8_t *local, uint32_t local_cap, uint32_t *cap)
{
    uint8_t *p = plat_alloc(FS_IO_CHUNK);
    if (p) {
        *cap = FS_IO_CHUNK;
        return p;
    }
    *cap = local_cap;
    return local;
}

static void io_buf_free(uint8_t *p, const uint8_t *local)
{
    if (p && p != local) plat_free(p);
}

static void mix_bytes(uint32_t *mix, const uint8_t *p, int n)
{
    int i;
    for (i = 0; i < n; i++) *mix = (*mix * 16777619u) ^ p[i];
}

static void mix_span(const char *native, uint32_t off, uint32_t n, uint32_t *mix)
{
    uint8_t buf[256];
    uint32_t got = 0;
    if (!n) return;
    if (n > sizeof(buf)) n = sizeof(buf);
    if (plat_fs_read(native, off, buf, n, &got) != 0 || got != n) {
        /* Failed or short read must change the digest so stale/weak samples cannot match. */
        *mix ^= 0xF00DFACEu ^ off ^ n;
        return;
    }
    mix_bytes(mix, buf, (int)got);
}

struct list_page {
    char *names;
    int ncap, count, *dirs;
    uint32_t *sizes, *mtimes;
};

static void copy_entry(void *ctx, const char *name, int dir, uint32_t size, uint32_t mtime)
{
    struct list_page *page = ctx;
    int i = page->count++;
    memcpy(page->names + i * page->ncap, name, strlen(name) + 1);
    if (page->dirs) page->dirs[i] = dir;
    if (page->sizes) page->sizes[i] = size;
    if (page->mtimes) page->mtimes[i] = mtime;
}

int plat_fs_list_page(const char *native, int start, int limit, char *names, int ncap,
                      int *dirs, uint32_t *sizes, uint32_t *mtimes, int *more, int *walked)
{
    struct list_page page = {names, ncap, 0, dirs, sizes, mtimes};
    if (!names) return -1;
    return plat_fs_walk(native, start, limit, ncap, 0, copy_entry, &page, more, walked);
}

static void mix_entry(void *ctx, const char *name, int dir, uint32_t size, uint32_t mtime)
{
    uint32_t *mix = ctx;
    mix_bytes(mix, (const uint8_t *)name, (int)strlen(name));
    *mix ^= size * 131u;
    *mix ^= mtime;
    if (dir) *mix ^= 0x80000000u;
}

static void etag_of_file(const char *native, uint32_t size, uint32_t mtime, int is_dir, char *out, int cap)
{
    uint32_t mix = size ^ (mtime * 16777619u);
    mcp_out o;
    mix_bytes(&mix, (const uint8_t *)native, (int)strlen(native));
    if (is_dir) {
        /* Keep the original order and truncation marker without reopening
         * the directory for every page. Skipped names consume budget too. */
        int walked = 0, more = 0;
        if (plat_fs_walk(native, 0, 4096, 128, 4096, mix_entry, &mix, &more, &walked) < 0) {
            out[0] = 0;
            return;
        }
        if (more) mix ^= 0x33333333u;
        mix ^= (uint32_t)walked * 17u;
    } else if (size) {
        /* Weak etag: size/mtime/path plus first and last 256 bytes.
         * Full-file mix reopens FIO for every chunk and stalls list/stat on the body.
         * High-integrity replacement still uses sha256. */
        uint32_t n = size > 256 ? 256 : size;
        mix_span(native, 0, n, &mix);
        if (size > 256) {
            uint32_t tail = size > 512 ? 256 : size - 256;
            mix_span(native, size - tail, tail, &mix);
        }
    }
    mcp_out_init(&o, out, cap);
    mcp_puts(&o, "e");
    mcp_put_u32(&o, size);
    mcp_putc(&o, '-');
    mcp_put_u32(&o, mtime);
    mcp_putc(&o, '-');
    mcp_put_u32(&o, mix);
}

void mcp_etag_of_path(const char *native, char *out, int cap)
{
    int is_dir = 0;
    uint32_t size = 0, mtime = 0, attr = 0;
    if (!out || cap < 2) return;
    out[0] = 0;
    if (!native) return;
    {
        int src = plat_fs_stat(native, &is_dir, &size, &mtime, &attr);
        if (src == -2 || src < 0) return;
    }
    etag_of_file(native, size, mtime, is_dir, out, cap);
}

static int need_media(const char *volume, mcp_err *err)
{
    if (!plat_fs_present(volume)) {
        mcp_err_set(err, "NO_MEDIA", "volume not present", 0, "not_applied");
        return -1;
    }
    return 0;
}

static int refuse_if_recording(mcp_err *err)
{
    if (plat_is_recording() || mcp_capture_busy) {
        mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "filesystem mutation refused while recording or capture is active", 0, "not_applied");
        return -1;
    }
    return 0;
}

/* a replacement failed after its staging file was moved away */
#define MCP_STAGE_USED (-2)

#ifdef MCP_HOST
int mcp_host_failpoint;
int mcp_host_fail_skip;
#endif

static int stage_unique(const char *native, char prefix, char *out, int cap);

static int preserve_dest(const char *native, char *bak, int bakcap, char *jpath, int jcap, mcp_err *err)
{
    jpath[0] = 0;
    mcp_fs_recover();
    if (stage_unique(native, 'B', bak, bakcap) < 0) {
        mcp_err_set(err, "CONFLICT", "no free name in the staging folder", 0, "not_applied");
        return -1;
    }
    if (journal_store(native[0], native, bak, jpath, jcap) < 0) {
        mcp_err_set(err, "IO_ERROR", "replacement journal write failed", 0, "not_applied");
        return -1;
    }
    if (plat_fs_rename(native, bak) < 0) {
        journal_clear_path(jpath);
        mcp_err_set(err, "IO_ERROR", "could not preserve destination", 0, "not_applied");
        return -1;
    }
    return 0;
}

static int preserved_interrupted(mcp_err *err)
{
#ifdef MCP_HOST
    if (mcp_host_failpoint == 1) {
        mcp_host_failpoint = 0;
        mcp_err_set(err, "IO_ERROR", "injected interruption after destination was preserved", 0, "unknown");
        return -1;
    }
#else
    (void)err;
#endif
    return 0;
}

static int release_preserved(const char *native, const char *bak, const char *jpath, int restore, mcp_err *err, const char *msg, const char *outcome)
{
    if (!restore) {
        plat_fs_remove(bak);
        journal_clear_path(jpath);
        return 0;
    }
    if (plat_fs_exists(native)) plat_fs_remove(native);
    if (plat_fs_exists(bak) && plat_fs_rename(bak, native) < 0) {
        mcp_err_set(err, "RECOVERY_REQUIRED", "destination restore failed", 0, "unknown");
        return -1;
    }
    if (plat_fs_exists(native)) journal_clear_path(jpath);
    mcp_err_set(err, "IO_ERROR", msg, 0, outcome);
    return -1;
}

static void stage_name(const char *native, const char *tag, char *out, int cap)
{
    mcp_out o;
    mcp_out_init(&o, out, cap);
    out[0] = native[0];
    out[1] = ':';
    out[2] = 0;
    mcp_out_init(&o, out, cap);
    mcp_putc(&o, native[0]);
    mcp_puts(&o, ":/MCPSTG/");
    mcp_puts(&o, tag);
    {
        char dir[16];
        dir[0] = native[0];
        dir[1] = ':';
        memcpy(dir + 2, "/MCPSTG", 8);
        if (!plat_fs_exists(dir)) plat_fs_mkdir(dir);
    }
}

/* 0 = found a free name */
static int stage_unique(const char *native, char prefix, char *out, int cap)
{
    int tries;
    /* Ids restart with the camera: do not take a name left by an interrupted change. */
    for (tries = 0; tries < 100; tries++) {
        char tag[16];
        mcp_out o;
        mcp_out_init(&o, tag, sizeof(tag));
        mcp_putc(&o, prefix);
        mcp_put_u32(&o, mcp_alloc_id());
        stage_name(native, tag, out, cap);
        if (!plat_fs_exists(out)) return 0;
    }
    return -1;
}

static int journal_failpoint(int point, const char *tmp, const char *jpath, int moved, mcp_err *err)
{
#ifdef MCP_HOST
    if (mcp_host_failpoint != point) return 0;
    mcp_host_failpoint = 0;
    if (!moved) {
        if (tmp && tmp[0]) plat_fs_remove(tmp);
        journal_clear_path(jpath);
        mcp_err_set(err, "IO_ERROR", "injected journal boundary", 0, "not_applied");
        return -1;
    }
    mcp_err_set(err, "IO_ERROR", "injected journal boundary", 0, "unknown");
    return -1;
#else
    (void)point;
    (void)tmp;
    (void)jpath;
    (void)moved;
    (void)err;
    return 0;
#endif
}

static int hash_file(const char *native, char hex[65], uint32_t *size_out, mcp_err *err);

/* Moving can be a copy. Keep the old file until the new one reads back right. */
static int finish_replace(const char *native, const char *want_hex, const char *bak, const char *jpath, mcp_err *err)
{
    char got_hex[65];
#ifdef MCP_HOST
    if (mcp_host_corrupt_publish) {
        mcp_host_corrupt_publish = 0;
        plat_fs_write_all(native, (const uint8_t *)"BAD", 3);
    }
#endif
    if (hash_file(native, got_hex, NULL, err) < 0 || strcmp(got_hex, want_hex) != 0) {
        int back;
        plat_fs_remove(native);
        back = !plat_fs_exists(native);
        if (back && plat_fs_exists(bak)) back = plat_fs_rename(bak, native) == 0;
        if (back) journal_clear_path(jpath);
        mcp_err_set(err, "CHECKSUM_MISMATCH", back ? "published file does not match the staged payload; original kept" :
                    "published file does not match the staged payload; an original is in the staging folder", 0,
                    back ? "not_applied" : "unknown");
        return MCP_STAGE_USED;
    }
    plat_fs_remove(bak);
    journal_clear_path(jpath);
    return 0;
}

static int staged_replace(const char *native, const uint8_t *buf, uint32_t len, mcp_err *err)
{
    char tmp[176];
    char bak[176];
    char want_hex[65];
    char jpath[40];
    uint8_t *check;
    uint32_t got = 0;
    int n;
    jpath[0] = 0;
    {
        char dir[16];
        dir[0] = native[0];
        dir[1] = ':';
        memcpy(dir + 2, "/MCPSTG", 8);
        if (!plat_fs_exists(dir) && plat_fs_mkdir(dir) < 0) {
            mcp_err_set(err, "IO_ERROR", "staging directory create failed", 0, "not_applied");
            return -1;
        }
        mcp_fs_recover();
        if (stage_unique(native, 'T', tmp, sizeof(tmp)) < 0 ||
            stage_unique(native, 'B', bak, sizeof(bak)) < 0) {
            mcp_err_set(err, "CONFLICT", "no free name in the staging folder", 0, "not_applied");
            return -1;
        }
    }
    (void)n;
    {
        uint64_t freeb = 0, total = 0;
        int writable = 0;
        uint32_t gen = 0;
        const char *vol = (native[0] == 'A') ? "cf" : "sd";
        plat_fs_space(vol, &freeb, &total, &writable, &gen);
        if (freeb != ~(uint64_t)0 && freeb && freeb < (uint64_t)len + 4096u) {
            mcp_err_set(err, "NO_SPACE", "insufficient free space for staged replacement", 0, "not_applied");
            return -1;
        }
        if (journal_store(native[0], native, bak, jpath, (int)sizeof(jpath)) < 0) {
            mcp_err_set(err, "IO_ERROR", "replacement journal write failed", 0, "not_applied");
            return -1;
        }
    }
    if (journal_failpoint(2, tmp, jpath, 0, err) < 0) return -1;
    if (plat_fs_write_all(tmp, buf, len) < 0) {
        plat_fs_remove(tmp);
        journal_clear_path(jpath);
        mcp_err_set(err, "IO_ERROR", "staging write failed", 0, "not_applied");
        return -1;
    }
    {
        /* Verify in chunks so the check never doubles the caller's buffer. */
        uint32_t step = len < 8192 ? len : 8192, off;
        check = plat_alloc(step ? step : 1);
        if (!check) {
            plat_fs_remove(tmp);
            journal_clear_path(jpath);
            mcp_err_set(err, "QUOTA_EXCEEDED", "verify buffer failed", 1, "not_applied");
            return -1;
        }
        for (off = 0; off < len; off += step) {
            uint32_t want = len - off < step ? len - off : step;
            if (plat_fs_read(tmp, off, check, want, &got) < 0 || got != want || memcmp(check, buf + off, want) != 0) {
                plat_free(check);
                plat_fs_remove(tmp);
                journal_clear_path(jpath);
                mcp_err_set(err, "IO_ERROR", "staging verify failed", 0, "not_applied");
                return -1;
            }
        }
        plat_free(check);
    }
    if (hash_file(tmp, want_hex, NULL, err) < 0) {
        plat_fs_remove(tmp);
        journal_clear_path(jpath);
        mcp_err_set(err, "IO_ERROR", "staging verify failed", 0, "not_applied");
        return -1;
    }
    if (journal_failpoint(3, tmp, jpath, 0, err) < 0) return -1;
    if (plat_fs_exists(native)) {
        plat_fs_remove(bak);
        if (plat_fs_rename(native, bak) < 0) {
            plat_fs_remove(tmp);
            journal_clear_path(jpath);
            mcp_err_set(err, "IO_ERROR", "could not preserve original", 0, "not_applied");
            return -1;
        }
    }
    if (journal_failpoint(4, tmp, jpath, 1, err) < 0) return -1;
    if (plat_fs_rename(tmp, native) < 0) {
        if (plat_fs_exists(bak)) plat_fs_rename(bak, native);
        plat_fs_remove(tmp);
        if (plat_fs_exists(native)) journal_clear_path(jpath);
        mcp_err_set(err, "IO_ERROR", "replace failed; original kept", 0, "not_applied");
        return -1;
    }
    if (journal_failpoint(5, tmp, jpath, 1, err) < 0) return -1;
    return finish_replace(native, want_hex, bak, jpath, err);
}

static int staged_replace_file(const char *native, const char *stage, mcp_err *err)
{
    char want_hex[65];
    char bak[176];
    char jpath[40];
    int n = 0;
    uint32_t size = 0, mtime = 0, attr = 0;
    jpath[0] = 0;
    int is_dir = 0;
    {
        char dir[16];
        dir[0] = native[0];
        dir[1] = ':';
        memcpy(dir + 2, "/MCPSTG", 8);
        if (!plat_fs_exists(dir)) plat_fs_mkdir(dir);
        mcp_fs_recover();
        if (stage_unique(native, 'B', bak, sizeof(bak)) < 0) {
            mcp_err_set(err, "CONFLICT", "no free name in the staging folder", 0, "not_applied");
            return -1;
        }
    }
    (void)n;
    {
        uint64_t freeb = 0, total = 0;
        int writable = 0;
        uint32_t gen = 0;
        const char *vol = (native[0] == 'A') ? "cf" : "sd";
        plat_fs_space(vol, &freeb, &total, &writable, &gen);
        {
            int src = plat_fs_stat(stage, &is_dir, &size, &mtime, &attr);
            if (src == -2) {
                mcp_err_set(err, "OUT_OF_RANGE", "staging file exceeds 32-bit size", 0, "not_applied");
                return -1;
            }
            if (src < 0) {
                mcp_err_set(err, "IO_ERROR", "staging file missing", 0, "not_applied");
                return -1;
            }
        }
        if (freeb != ~(uint64_t)0 && freeb && freeb < (uint64_t)size + 4096u) {
            mcp_err_set(err, "NO_SPACE", "insufficient free space for staged replacement", 0, "not_applied");
            return -1;
        }
        if (journal_store(native[0], native, bak, jpath, (int)sizeof(jpath)) < 0) {
            mcp_err_set(err, "IO_ERROR", "replacement journal write failed", 0, "not_applied");
            return -1;
        }
    }
    if (journal_failpoint(2, NULL, jpath, 0, err) < 0) return -1;
    if (hash_file(stage, want_hex, NULL, err) < 0) {
        journal_clear_path(jpath);
        mcp_err_set(err, "IO_ERROR", "staging verify failed", 0, "not_applied");
        return -1;
    }
    if (journal_failpoint(3, stage, jpath, 0, err) < 0) return -1;
    if (plat_fs_exists(native)) {
        plat_fs_remove(bak);
        if (plat_fs_rename(native, bak) < 0) {
            journal_clear_path(jpath);
            mcp_err_set(err, "IO_ERROR", "could not preserve original", 0, "not_applied");
            return -1;
        }
    }
    if (journal_failpoint(4, stage, jpath, 1, err) < 0) return -1;
    if (plat_fs_rename(stage, native) < 0) {
        if (plat_fs_exists(bak)) plat_fs_rename(bak, native);
        if (plat_fs_exists(native)) journal_clear_path(jpath);
        mcp_err_set(err, "IO_ERROR", "replace failed; original kept", 0, "not_applied");
        return -1;
    }
    if (journal_failpoint(5, stage, jpath, 1, err) < 0) return -1;
    return finish_replace(native, want_hex, bak, jpath, err);
}

static int copy_chunks(const char *src, const char *dst, uint32_t start, uint32_t len, uint32_t dst_off)
{
    uint8_t local[256];
    uint32_t cap = 0, done = 0, got = 0;
    uint8_t *buf = io_buf(local, sizeof(local), &cap);
    int rc = 0;
    while (done < len) {
        uint32_t chunk = len - done;
        if (chunk > cap) chunk = cap;
        if (plat_fs_read(src, start + done, buf, chunk, &got) < 0 || got != chunk ||
            plat_fs_write_chunk(dst, dst_off + done, buf, chunk) < 0) {
            rc = -1;
            break;
        }
        done += chunk;
    }
    io_buf_free(buf, local);
    return rc;
}

static int files_match(const char *a, const char *b)
{
    uint32_t sa = 0, sb = 0, ma = 0, mb = 0, aa = 0, ab = 0, off = 0, ga = 0, gb = 0;
    int da = 0, db = 0;
    uint8_t local[512];
    uint8_t *buf, *ba, *bb;
    uint32_t cap = 0, half;
    int same = 1;
    if (plat_fs_stat(a, &da, &sa, &ma, &aa) < 0 || plat_fs_stat(b, &db, &sb, &mb, &ab) < 0) return 0;
    if (da || db || sa != sb) return 0;
    buf = io_buf(local, sizeof(local), &cap);
    half = cap / 2;
    ba = buf;
    bb = buf + half;
    while (off < sa) {
        uint32_t chunk = sa - off;
        if (chunk > half) chunk = half;
        if (plat_fs_read(a, off, ba, chunk, &ga) < 0 || plat_fs_read(b, off, bb, chunk, &gb) < 0 ||
            ga != chunk || gb != chunk || memcmp(ba, bb, chunk) != 0) {
            same = 0;
            break;
        }
        off += chunk;
    }
    io_buf_free(buf, local);
    return same;
}

static int resolve(const jobject *args, const char *vkey, const char *pkey, char *volume, char *logical, char *native, int write, mcp_err *err)
{
    if (json_get_str(args, vkey, volume, 4, 1, err) < 0) return -1;
    if (json_get_str(args, pkey, logical, MCP_PATH_MAX, 1, err) < 0) return -1;
    {
        char tmp[MCP_PATH_MAX];
        strncpy(tmp, logical, MCP_PATH_MAX - 1);
        tmp[MCP_PATH_MAX - 1] = 0;
        if (mcp_path_normalize(volume, tmp, logical, MCP_PATH_MAX, err) < 0) return -1;
    }
    if (need_media(volume, err) < 0) return -1;
    if (write && mcp_path_protected(logical)) {
        mcp_err_set(err, "PERMISSION_DENIED", "protected path", 0, "not_applied");
        return -1;
    }
    return mcp_path_to_native(volume, logical, native, 160, err);
}

static int parse_u64s(const jobject *args, const char *key, uint64_t *out, int required, mcp_err *err)
{
    char buf[24];
    int i;
    uint64_t v = 0;
    int r = json_get_str(args, key, buf, sizeof(buf), required, err);
    if (r <= 0) { *out = 0; return r; }
    if (!buf[0]) { *out = 0; return 1; }
    for (i = 0; buf[i]; i++) {
        if (buf[i] < '0' || buf[i] > '9') {
            mcp_err_set(err, "INVALID_ARGUMENT", "u64s must be decimal digits", 0, "not_applied");
            return -1;
        }
        if (v > (UINT64_MAX - (uint64_t)(buf[i]-'0')) / 10u) {
            mcp_err_set(err, "OUT_OF_RANGE", "u64s overflow", 0, "not_applied");
            return -1;
        }
        v = v * 10u + (uint64_t)(buf[i]-'0');
    }
    *out = v;
    return 1;
}

static void put_handle_id(mcp_out *r, const char *prefix, mcp_handle *h)
{
    char id[MCP_ID_MAX];
    mcp_id_from_u32(id, prefix, h->id, h->generation);
    mcp_put_json_str(r, id);
}

static int stat_or_err(const char *native, int *is_dir, uint32_t *size, uint32_t *mtime, uint32_t *attr, mcp_err *err)
{
    int src = plat_fs_stat(native, is_dir, size, mtime, attr);
    if (src == -2) {
        mcp_err_set(err, "OUT_OF_RANGE", "file exceeds 32-bit size", 0, "not_applied");
        return -1;
    }
    if (src < 0) {
        mcp_err_set(err, "NOT_FOUND", "path not found", 0, "not_applied");
        return -1;
    }
    return 0;
}

static int hash_file(const char *native, char hex[65], uint32_t *size_out, mcp_err *err)
{
    uint8_t *buf;
    uint32_t size = 0, got = 0, off = 0;
    int is_dir = 0;
    uint32_t mtime = 0, attr = 0;
    if (stat_or_err(native, &is_dir, &size, &mtime, &attr, err) < 0) return -1;
    if (is_dir) {
        mcp_err_set(err, "INVALID_ARGUMENT", "path is a directory", 0, "not_applied");
        return -1;
    }
    {
        sha256_ctx ctx;
        uint8_t digest[32];
        static const char *hexd = "0123456789abcdef";
        int hi;
        /* Every read reopens the file; read large files in fewer, larger pieces. */
        uint32_t cap = size > MCP_FILE_STAGE_MAX ? 262144u : FS_IO_CHUNK;
        buf = plat_alloc(cap);
        if (!buf && cap > FS_IO_CHUNK) {
            cap = FS_IO_CHUNK;
            buf = plat_alloc(cap);
        }
        if (!buf) {
            cap = 1024;
            buf = plat_alloc(cap);
        }
        if (!buf) {
            mcp_err_set(err, "QUOTA_EXCEEDED", "hash buffer allocation failed", 1, "not_applied");
            return -1;
        }
        sha256_init(&ctx);
        while (off < size) {
            uint32_t chunk = size - off;
            if (chunk > cap) chunk = cap;
            if (plat_fs_read(native, off, buf, chunk, &got) < 0 || got != chunk) {
                plat_free(buf);
                mcp_err_set(err, "IO_ERROR", "read failed", 1, "unknown");
                return -1;
            }
            sha256_update(&ctx, buf, got);
            off += got;
        }
        sha256_final(&ctx, digest);
        for (hi = 0; hi < 32; hi++) {
            hex[hi * 2] = hexd[digest[hi] >> 4];
            hex[hi * 2 + 1] = hexd[digest[hi] & 15];
        }
        hex[64] = 0;
        plat_free(buf);
    }
    if (size_out) *size_out = size;
    return 0;
}

static int check_etag(const char *native, const char *expected, mcp_err *err)
{
    int is_dir = 0;
    uint32_t size = 0, mtime = 0, attr = 0;
    char etag[48];
    if (!expected || !expected[0]) return 0;
    if (stat_or_err(native, &is_dir, &size, &mtime, &attr, err) < 0) return -1;
    etag_of_file(native, size, mtime, is_dir, etag, sizeof(etag));
    if (strcmp(etag, expected) != 0) {
        mcp_err_set(err, "CONFLICT", "etag mismatch", 0, "not_applied");
        return -1;
    }
    return 0;
}

static int need_space(const char *volume, uint64_t bytes, mcp_err *err)
{
    uint64_t freeb = 0, total = 0;
    int writable = 0;
    uint32_t gen = 0;
    plat_fs_space(volume, &freeb, &total, &writable, &gen);
    if (freeb != ~(uint64_t)0 && freeb < bytes) {
        mcp_err_set(err, "NO_SPACE", "insufficient free space", 0, "not_applied");
        return -1;
    }
    return 0;
}

#define MCP_DEL_FILES 16
#define MCP_DEL_DEPTH 4
#define MCP_DEL_STEPS 48

static int del_join(char *out, int cap, const char *base, const char *name)
{
    int k = 0;
    const char *p = base;
    if (!out || cap < 2 || !base || !name) return -1;
    while (*p && k + 1 < cap) out[k++] = *p++;
    if (*p) return -1;
    if (k > 0 && out[k - 1] != '/' && k + 1 < cap) out[k++] = '/';
    p = name;
    while (*p && k + 1 < cap) out[k++] = *p++;
    out[k] = 0;
    return *p ? -1 : 0;
}

static int refuse_protected_native(const char *native, mcp_err *err)
{
    char logical[MCP_PATH_MAX];
    char norm[MCP_PATH_MAX];
    int i = 0;
    if (!native || native[1] != ':' || native[2] != '/') {
        mcp_err_set(err, "INVALID_ARGUMENT", "delete path is not a volume path", 0, "not_applied");
        return -1;
    }
    while (native[2 + i] && i + 1 < MCP_PATH_MAX) {
        logical[i] = native[2 + i];
        i++;
    }
    logical[i] = 0;
    if (mcp_path_normalize("sd", logical, norm, sizeof(norm), err) < 0) {
        mcp_err_set(err, "PERMISSION_DENIED", "protected path", 0, "not_applied");
        return -1;
    }
    if (mcp_path_protected(norm)) {
        mcp_err_set(err, "PERMISSION_DENIED", "protected path", 0, "not_applied");
        return -1;
    }
    return 0;
}

static int del_add_step(char steps[][176], int *nsteps, const char *path, mcp_err *err)
{
    int k = 0;
    if (*nsteps >= MCP_DEL_STEPS) {
        mcp_err_set(err, "OUT_OF_RANGE", "delete plan is too large", 0, "not_applied");
        return -1;
    }
    while (path[k] && k + 1 < 176) {
        steps[*nsteps][k] = path[k];
        k++;
    }
    steps[*nsteps][k] = 0;
    (*nsteps)++;
    return 0;
}

/* Collect delete steps: files first within each directory, then the directory itself.
 * Entries are re-read by index so each level keeps only one name on the worker stack. */
static int del_plan_tree(const char *native, int depth, int *files, uint32_t *bytes,
                        char steps[][176], int *nsteps, mcp_err *err)
{
    char name[128];
    char child[176];
    int n = 0, i, child_dir = 0, lrc;
    uint32_t csz = 0, cmt = 0;
    if (depth > MCP_DEL_DEPTH) {
        mcp_err_set(err, "UNSUPPORTED", "directory nesting exceeds the delete plan", 0, "not_applied");
        return -1;
    }
    if (refuse_protected_native(native, err) < 0) return -1;
    for (;;) {
        lrc = plat_fs_list(native, n, name, (int)sizeof(name), &child_dir, &csz, &cmt);
        if (lrc < 0) {
            mcp_err_set(err, "OUT_OF_RANGE", "directory entry name exceeds list buffer", 0, "not_applied");
            return -1;
        }
        if (lrc == 0) break;
        if (++n > MCP_DEL_FILES) {
            mcp_err_set(err, "OUT_OF_RANGE", "directory has more than 16 direct entries", 0, "not_applied");
            return -1;
        }
    }
    for (i = 0; i < n; i++) {
        lrc = plat_fs_list(native, i, name, (int)sizeof(name), &child_dir, &csz, &cmt);
        if (lrc <= 0) {
            mcp_err_set(err, "CONFLICT", "directory changed while planning the delete", 1, "not_applied");
            return -1;
        }
        if (del_join(child, (int)sizeof(child), native, name) < 0) {
            mcp_err_set(err, "OUT_OF_RANGE", "delete path does not fit", 0, "not_applied");
            return -1;
        }
        if (refuse_protected_native(child, err) < 0) return -1;
        if (child_dir) {
            if (depth + 1 > MCP_DEL_DEPTH) {
                mcp_err_set(err, "UNSUPPORTED", "directory nesting exceeds the delete plan", 0, "not_applied");
                return -1;
            }
            if (del_plan_tree(child, depth + 1, files, bytes, steps, nsteps, err) < 0) return -1;
        } else {
            if (*files >= MCP_DEL_FILES) {
                mcp_err_set(err, "OUT_OF_RANGE", "recursive delete accepts at most 16 files", 0, "not_applied");
                return -1;
            }
            if (*bytes + csz < *bytes) {
                mcp_err_set(err, "OUT_OF_RANGE", "directory contents exceed the delete plan", 0, "not_applied");
                return -1;
            }
            if (del_add_step(steps, nsteps, child, err) < 0) return -1;
            (*files)++;
            *bytes += csz;
        }
    }
    return del_add_step(steps, nsteps, native, err);
}

static void mkdir_created_details(mcp_err *err, char made[][120], int made_n)
{
    mcp_out d;
    int k;
    if (!made_n) return;
    mcp_out_init(&d, err->details, (int)sizeof(err->details));
    mcp_puts(&d, "{\"created\":[");
    for (k = 0; k < made_n; k++)
        if (mcp_put_list_item(&d, k, made[k], 32) < 0) break;
    mcp_puts(&d, k < made_n ? "],\"created_truncated\":true}" : "]}");
}

int mcp_svc_fs(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    char volume[8], logical[MCP_PATH_MAX + 1], native[160];
    if (strcmp(name, "fs_volumes") == 0) {
        const char *vols[2] = {"cf", "sd"};
        int i, first = 1;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"volumes\":[");
        for (i = 0; i < 2; i++) {
            uint64_t freeb = 0, total = 0;
            int writable = 0;
            uint32_t gen = 0;
            int present = plat_fs_present(vols[i]);
            if (present) plat_fs_space(vols[i], &freeb, &total, &writable, &gen);
            if (!first) mcp_putc(r, ',');
            first = 0;
            mcp_puts(r, "{\"id\":");
            mcp_put_json_str(r, vols[i]);
            mcp_puts(r, ",\"present\":");
            mcp_puts(r, present ? "true" : "false");
            mcp_puts(r, ",\"filesystem\":null,\"capacity\":");
            if (total) mcp_put_u64s(r, total); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free\":");
            if (freeb == ~(uint64_t)0) mcp_puts(r, "null"); else mcp_put_u64s(r, freeb);
            mcp_puts(r, ",\"writable\":");
            if (writable < 0) mcp_puts(r, "null"); else mcp_puts(r, writable ? "true" : "false");
            mcp_puts(r, ",\"media_generation\":");
            mcp_put_u32(r, gen);
            mcp_puts(r, ",\"max_file_bytes\":");
            mcp_put_u64s(r, MCP_FILE_STAGE_MAX);
            mcp_puts(r, ",\"max_create_bytes\":");
            mcp_put_u64s(r, MCP_FILE_CREATE_MAX);
            mcp_puts(r, ",\"seek\":\"32-bit-sequential\"");
            mcp_putc(r, '}');
        }
        mcp_puts(r, "]}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_list") == 0) {
        int32_t limit = 32;
        char cursor[32];
        int start = 0, emitted = 0;
        if (resolve(args, "volume", "path", volume, logical, native, 0, err) < 0) return -1;
        {
            int is_dir = 0;
            uint32_t size = 0, mtime = 0, attr = 0;
            if (stat_or_err(native, &is_dir, &size, &mtime, &attr, err) < 0) return -1;
            if (!is_dir) {
                mcp_err_set(err, "INVALID_ARGUMENT", "path is not a directory", 0, "not_applied");
                return -1;
            }
        }
        if (json_get_i32(args, "limit", &limit, 0, err) < 0) return -1;
        if (limit <= 0 || limit > 32) limit = 32;
        if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        if (cursor[0]) {
            const char *p = cursor;
            uint32_t idx = 0, cgen = 0, gen = 0;
            uint64_t fb = 0, tb = 0;
            int wr = 0;
            if (*p < '0' || *p > '9') {
                mcp_err_set(err, "INVALID_ARGUMENT", "directory cursor is not a generation index", 0, "not_applied");
                return -1;
            }
            while (*p >= '0' && *p <= '9') {
                uint32_t digit = (uint32_t)(*p++ - '0');
                if (idx > 429496729u || (idx == 429496729u && digit > 5)) {
                    mcp_err_set(err, "OUT_OF_RANGE", "directory cursor index is too large", 0, "not_applied");
                    return -1;
                }
                idx = idx * 10u + digit;
            }
            if (*p != ':') {
                mcp_err_set(err, "INVALID_ARGUMENT", "directory cursor must include media generation", 0, "not_applied");
                return -1;
            }
            p++;
            if (*p < '0' || *p > '9') {
                mcp_err_set(err, "INVALID_ARGUMENT", "directory cursor generation is missing", 0, "not_applied");
                return -1;
            }
            while (*p >= '0' && *p <= '9') {
                uint32_t digit = (uint32_t)(*p++ - '0');
                if (cgen > 429496729u || (cgen == 429496729u && digit > 5)) {
                    mcp_err_set(err, "OUT_OF_RANGE", "directory cursor generation is too large", 0, "not_applied");
                    return -1;
                }
                cgen = cgen * 10u + digit;
            }
            if (*p != ':') {
                mcp_err_set(err, "INVALID_ARGUMENT", "directory cursor must include the path tag", 0, "not_applied");
                return -1;
            }
            p++;
            {
                char tag[9];
                int ti;
                fs_list_path_tag(volume, logical, tag);
                for (ti = 0; ti < 8; ti++) {
                    char c = p[ti];
                    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "directory cursor path tag is invalid", 0, "not_applied");
                        return -1;
                    }
                    if (c != tag[ti]) {
                        mcp_err_set(err, "CONFLICT", "directory cursor does not match this path", 0, "not_applied");
                        return -1;
                    }
                }
                if (p[8]) {
                    mcp_err_set(err, "INVALID_ARGUMENT", "directory cursor has trailing characters", 0, "not_applied");
                    return -1;
                }
            }
            plat_fs_space(volume, &fb, &tb, &wr, &gen);
            if (cgen != gen) {
                mcp_err_set(err, "CONFLICT", "directory cursor media generation changed", 0, "not_applied");
                return -1;
            }
            start = (int)idx;
        }
        {
            char names[32][128];
            int isdirs[32];
            uint32_t sizes[32], mtimes[32];
            int has_more = 0, filled, walked = 0, i;
            if (limit > 32) limit = 32;
            filled = plat_fs_list_page(native, start, limit, &names[0][0], 128,
                                      isdirs, sizes, mtimes, &has_more, &walked);
            if (filled < 0) {
                mcp_err_set(err, "OUT_OF_RANGE", "directory entry name exceeds list buffer", 0, "not_applied");
                return -1;
            }
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"entries\":[");
            for (i = 0; i < filled; i++) {
                char etag[48];
                char child[176];
                int cn = 0;
                int is_dir = isdirs[i];
                uint32_t size = sizes[i], mtime = mtimes[i];
                const char *nm = names[i];
                while (native[cn] && cn + 1 < (int)sizeof(child)) {
                    child[cn] = native[cn];
                    cn++;
                }
                if (cn > 0 && child[cn - 1] != '/' && cn + 1 < (int)sizeof(child)) child[cn++] = '/';
                {
                    int ni = 0;
                    while (nm[ni] && cn + 1 < (int)sizeof(child)) child[cn++] = nm[ni++];
                }
                child[cn] = 0;
                if (grant_key_path(child + 2)) continue;
                if (emitted) mcp_putc(r, ',');
                if (cn > 127 || (int)strlen(nm) >= MCP_PATH_MAX) {
                    /* Keep emitting other entries; omit etag when the join cannot be addressed. */
                    mcp_puts(r, "{\"name\":");
                    mcp_put_json_str(r, nm);
                    mcp_puts(r, ",\"type\":");
                    mcp_put_json_str(r, is_dir ? "dir" : "file");
                    mcp_puts(r, ",\"size\":");
                    mcp_put_u64s(r, size);
                    mcp_puts(r, ",\"mtime\":");
                    if (mtime) mcp_put_u32(r, mtime); else mcp_puts(r, "null");
                    mcp_puts(r, ",\"etag\":null,\"reason\":\"path exceeds filesystem limit\"}");
                    emitted++;
                    continue;
                }
                {
                    int sd = 0;
                    uint32_t ss = 0;
                    {
                        int src = plat_fs_probe(child, &sd, &ss);
                        if (src == 0) {
                            is_dir = sd;
                            size = ss;
                        } else if (src == -2) {
                            mcp_puts(r, "{\"name\":");
                            mcp_put_json_str(r, nm);
                            mcp_puts(r, ",\"type\":\"file\",\"size\":null,\"mtime\":");
                            if (mtime) mcp_put_u32(r, mtime); else mcp_puts(r, "null");
                            mcp_puts(r, ",\"etag\":null,\"reason\":\"file exceeds 32-bit size\"}");
                            emitted++;
                            continue;
                        }
                    }
                }
                etag_of_file(child, size, mtime, is_dir, etag, sizeof(etag));
                mcp_puts(r, "{\"name\":");
                mcp_put_json_str(r, nm);
                mcp_puts(r, ",\"type\":");
                mcp_put_json_str(r, is_dir ? "dir" : "file");
                mcp_puts(r, ",\"size\":");
                mcp_put_u64s(r, size);
                mcp_puts(r, ",\"mtime\":");
                if (mtime) mcp_put_u32(r, mtime); else mcp_puts(r, "null");
                mcp_puts(r, ",\"etag\":");
                mcp_put_json_str(r, etag);
                mcp_putc(r, '}');
                emitted++;
            }
            mcp_puts(r, "],\"next_cursor\":");
            if (has_more) {
                char cbuf[32];
                mcp_out co;
                uint32_t gen = 0;
                uint64_t fb = 0, tb = 0;
                int wr = 0;
                plat_fs_space(volume, &fb, &tb, &wr, &gen);
                mcp_out_init(&co, cbuf, sizeof(cbuf));
                mcp_put_i32(&co, start + walked);
                mcp_putc(&co, ':');
                mcp_put_u32(&co, gen);
                mcp_putc(&co, ':');
                {
                    char tag[9];
                    fs_list_path_tag(volume, logical, tag);
                    mcp_puts(&co, tag);
                }
                mcp_put_json_str(r, cbuf);
            } else mcp_puts(r, "null");
            mcp_putc(r, '}');
            mcp_write_ok_suffix(r);
            return 0;
        }
    }
    if (strcmp(name, "fs_stat") == 0) {
        int is_dir = 0;
        uint32_t size = 0, mtime = 0, attr = 0;
        char etag[48];
        if (resolve(args, "volume", "path", volume, logical, native, 0, err) < 0) return -1;
        if (stat_or_err(native, &is_dir, &size, &mtime, &attr, err) < 0) return -1;
        etag_of_file(native, size, mtime, is_dir, etag, sizeof(etag));
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"identity\":");
        mcp_put_json_str(r, native);
        mcp_puts(r, ",\"size\":");
        mcp_put_u64s(r, size);
        mcp_puts(r, ",\"type\":");
        mcp_put_json_str(r, is_dir ? "dir" : "file");
        mcp_puts(r, ",\"mtime\":");
        if (mtime) mcp_put_u32(r, mtime); else mcp_puts(r, "null");
        mcp_puts(r, ",\"attributes\":");
        mcp_put_u32(r, attr);
        mcp_puts(r, ",\"etag\":");
        mcp_put_json_str(r, etag);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_mkdir") == 0) {
        int parents = 0;
        if (resolve(args, "volume", "path", volume, logical, native, 1, err) < 0) return -1;
        if (refuse_if_recording(err) < 0) return -1;
        if (need_space(volume, 4096, err) < 0) return -1;
        if (json_get_bool(args, "parents", &parents, 0, 0, err) < 0) return -1;
        {
            char made[8][120];
            int made_n = 0;
            int i;
            if (parents) {
                char acc[160];
                int slash = 0;
                strncpy(acc, native, sizeof(acc) - 1);
                acc[sizeof(acc)-1] = 0;
                for (i = 0; acc[i]; i++) {
                    if (acc[i] == '/' && slash++ >= 1) {
                        char save = acc[i];
                        const char *shown;
                        acc[i] = 0;
                        if (!plat_fs_exists(acc)) {
                            if (made_n >= 8 || plat_fs_mkdir(acc) < 0) {
                                mcp_err_set(err, made_n ? "PARTIAL" : "IO_ERROR",
                                    made_n ? "a later parent directory was not created" : "parent directory create failed",
                                    0, made_n ? "partially_applied" : "not_applied");
                                mkdir_created_details(err, made, made_n);
                                return -1;
                            }
                            shown = (acc[1] == ':') ? acc + 2 : acc;
                            strncpy(made[made_n], shown, sizeof(made[0]) - 1);
                            made[made_n][sizeof(made[0]) - 1] = 0;
                            made_n++;
                        }
                        acc[i] = save;
                    }
                }
            }
            if (plat_fs_exists(native)) {
                mcp_err_set(err, "CONFLICT", "directory already exists", 0, "not_applied");
                return -1;
            }
            if (made_n >= 8 || plat_fs_mkdir(native) < 0) {
                mcp_err_set(err, made_n ? "PARTIAL" : "IO_ERROR", "mkdir failed", 0,
                    made_n ? "partially_applied" : "not_applied");
                mkdir_created_details(err, made, made_n);
                return -1;
            }
            strncpy(made[made_n], logical, sizeof(made[0]) - 1);
            made[made_n][sizeof(made[0]) - 1] = 0;
            made_n++;
            mcp_bump_revision();
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"created\":[");
            for (i = 0; i < made_n; i++) {
                if (i) mcp_putc(r, ',');
                mcp_put_json_str(r, made[i]);
            }
            mcp_puts(r, "]}");
            mcp_write_ok_suffix(r);
            return 0;
        }
    }
    if (strcmp(name, "fs_create") == 0) {
        int exclusive = 1;
        if (resolve(args, "volume", "path", volume, logical, native, 1, err) < 0) return -1;
        if (refuse_if_recording(err) < 0) return -1;
        if (json_get_bool(args, "exclusive", &exclusive, 0, 1, err) < 0) return -1;
        if (plat_fs_exists(native)) {
            int is_dir = 0;
            uint32_t size = 0, mt = 0, at = 0;
            {
                int src = plat_fs_stat(native, &is_dir, &size, &mt, &at);
                if (src == -2) {
                    mcp_err_set(err, "OUT_OF_RANGE", "file exceeds 32-bit size", 0, "not_applied");
                    return -1;
                }
                if (src < 0 || is_dir) {
                    mcp_err_set(err, "INVALID_ARGUMENT", "path is a directory", 0, "not_applied");
                    return -1;
                }
            }
            if (exclusive) {
                mcp_err_set(err, "CONFLICT", "file exists", 0, "not_applied");
                return -1;
            }
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"path\":");
            mcp_put_json_str(r, logical);
            mcp_puts(r, ",\"created\":false,\"size\":");
            mcp_put_u64s(r, size);
            mcp_putc(r, '}');
            mcp_write_ok_suffix(r);
            return 0;
        }
        if (need_space(volume, 4096, err) < 0) return -1;
        if (plat_fs_create(native, 1) < 0) {
            mcp_err_set(err, "IO_ERROR", "create failed", 0, "not_applied");
            return -1;
        }
        mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"path\":");
        mcp_put_json_str(r, logical);
        mcp_puts(r, ",\"created\":true,\"size\":\"0\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_read") == 0) {
        uint64_t offset = 0;
        uint32_t length = 256;
        uint32_t requested = 256;
        uint32_t size = 0, mtime = 0, attr = 0, got = 0;
        int is_dir = 0;
        uint8_t buf[257];
        char expected[129];
        if (resolve(args, "volume", "path", volume, logical, native, 0, err) < 0) return -1;
        if (parse_u64s(args, "offset", &offset, 0, err) < 0) return -1;
        if (json_get_u32(args, "length", &length, 0, err) < 0) return -1;
        requested = length;
        if (json_get_str(args, "expected_etag", expected, sizeof(expected), 0, err) < 0) return -1;
        if (check_etag(native, expected, err) < 0) return -1;
        if (stat_or_err(native, &is_dir, &size, &mtime, &attr, err) < 0) return -1;
        if (is_dir) {
            mcp_err_set(err, "INVALID_ARGUMENT", "path is a directory", 0, "not_applied");
            return -1;
        }
        if (length > 256) length = 256;
        if (offset > size) {
            mcp_err_set(err, "OUT_OF_RANGE", "offset past end", 0, "not_applied");
            return -1;
        }
        if (offset + length > size) length = size - (uint32_t)offset;
        if (plat_fs_read(native, (uint32_t)offset, buf, length, &got) < 0) {
            mcp_err_set(err, "IO_ERROR", "read failed", 1, "unknown");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"size\":");
        mcp_put_u64s(r, size);
        mcp_puts(r, ",\"etag\":");
        {
            char etag[48];
            /* check_etag() just read the whole file to match `expected`;
             * reuse it rather than reading the file a second time. */
            if (expected[0] && strlen(expected) < sizeof(etag)) strcpy(etag, expected);
            else etag_of_file(native, size, mtime, is_dir, etag, sizeof(etag));
            mcp_put_json_str(r, etag);
            {
            mcp_handle *h = mcp_handle_alloc(1);
            if (!h) {
                mcp_err_set(err, "QUOTA_EXCEEDED", "no free handles or transfer memory", 1, "not_applied");
                return -1;
            }
            strncpy(h->volume, volume, 3);
            /* Point the bulk handle at the source file. Never mkdir/copy on the
             * read path (host profile can be read-only while the menu unlock is on). */
            strncpy(h->path, native, sizeof(h->path) - 1);
            h->size = size;
            h->mtime = mtime;
            h->etag_checked = 1;
            h->offset = (uint32_t)offset;
            h->stage_path[0] = 0;
            strncpy(h->expected_etag, etag, sizeof(h->expected_etag) - 1);
            h->expected_etag[sizeof(h->expected_etag) - 1] = 0;
            h->etag_seq = mcp_mutation_seq;
            mcp_puts(r, ",\"object_id\":");
            put_handle_id(r, "obj-", h);
            mcp_puts(r, ",\"bulk_handle\":");
            mcp_put_u32(r, h->id);
            mcp_puts(r, ",\"handle_size\":");
            mcp_put_u32(r, size > (uint32_t)offset ? size - (uint32_t)offset : 0);
            }
        }
        if (got <= 128) {
            if (json_utf8_ok((char *)buf, (int)got)) {
                int zi, has_nul = 0;
                for (zi = 0; zi < (int)got; zi++) if (buf[zi] == 0) has_nul = 1;
                if (!has_nul) {
                    mcp_puts(r, ",\"text\":");
                    buf[got] = 0;
                    mcp_put_json_str(r, (char *)buf);
                }
            }
            mcp_puts(r, ",\"hex\":");
            mcp_put_hex(r, buf, (int)got);
        }
        mcp_puts(r, ",\"returned\":");
        mcp_put_u32(r, got);
        if (requested > 256) mcp_puts(r, ",\"truncated\":true");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_write_begin") == 0) {
        char mode[12];
        uint64_t size = 0;
        mcp_handle *h;
        char sha[65];
        char expected[129];
        if (resolve(args, "volume", "path", volume, logical, native, 1, err) < 0) return -1;
        if (refuse_if_recording(err) < 0) return -1;
        if (json_get_str(args, "mode", mode, sizeof(mode), 1, err) < 0) return -1;
        if (parse_u64s(args, "size", &size, 1, err) < 0) return -1;
        if (json_get_str(args, "sha256", sha, sizeof(sha), 0, err) < 0) return -1;
        if (json_get_str(args, "expected_etag", expected, sizeof(expected), 0, err) < 0) return -1;
        if (strcmp(mode, "create") && strcmp(mode, "replace") && strcmp(mode, "append") && strcmp(mode, "patch")) {
            mcp_err_set(err, "INVALID_ARGUMENT", "unknown write mode", 0, "not_applied");
            return -1;
        }
        if (size > (strcmp(mode, "create") == 0 ? MCP_FILE_CREATE_MAX : MCP_FILE_STAGE_MAX)) {
            mcp_err_set(err, "QUOTA_EXCEEDED", "upload exceeds staging limit", 0, "not_applied");
            return -1;
        }
        if (need_space(volume, size + 4096u, err) < 0) return -1;
        if ((strcmp(mode, "replace") == 0 || strcmp(mode, "append") == 0 || strcmp(mode, "patch") == 0)) {
            if (!expected[0]) {
                mcp_err_set(err, "INVALID_ARGUMENT", "expected_etag is required for replace, append and patch", 0, "not_applied");
                return -1;
            }
            if (check_etag(native, expected, err) < 0) return -1;
        }
        if (strcmp(mode, "create") == 0 && plat_fs_exists(native)) {
            mcp_err_set(err, "CONFLICT", "file exists", 0, "not_applied");
            return -1;
        }
        {
            int hi;
            for (hi = 0; hi < MCP_HANDLES; hi++) {
                if (mcp_handles[hi].used && mcp_handles[hi].kind == 2 && strcmp(mcp_handles[hi].path, native) == 0) {
                    mcp_err_set(err, "BUSY", "upload already open for this path", 1, "not_applied");
                    return -1;
                }
            }
        }
        if ((int)strlen(native) + 12 > 127) {
            mcp_err_set(err, "INVALID_ARGUMENT", "path too long for staging", 0, "not_applied");
            return -1;
        }
        h = mcp_handle_alloc(2);
        if (!h) {
            mcp_err_set(err, "QUOTA_EXCEEDED", "no free handles or transfer memory", 1, "not_applied");
            return -1;
        }
        strncpy(h->volume, volume, 3);
        strncpy(h->path, native, sizeof(h->path) - 1);
        {
            char dir[16];
            char tag[16];
            mcp_out to;
            dir[0] = native[0];
            dir[1] = ':';
            memcpy(dir + 2, "/MCPSTG", 8);
            if (!plat_fs_exists(dir) && plat_fs_mkdir(dir) < 0) {
                mcp_handle_release(h);
                mcp_err_set(err, "IO_ERROR", "staging directory create failed", 0, "not_applied");
                return -1;
            }
            mcp_out_init(&to, tag, sizeof(tag));
            mcp_putc(&to, 'U');
            mcp_put_u32(&to, h->id);
            stage_name(native, tag, h->stage_path, sizeof(h->stage_path));
            if (plat_fs_exists(h->stage_path)) {
                mcp_handle_release(h);
                mcp_err_set(err, "CONFLICT", "staging name already exists", 0, "not_applied");
                return -1;
            }
            if ((int)strlen(h->stage_path) > 127) {
                mcp_handle_release(h);
                mcp_err_set(err, "INVALID_ARGUMENT", "path too long for staging", 0, "not_applied");
                return -1;
            }
            if (plat_fs_write_all(h->stage_path, (const uint8_t *)"", 0) < 0) {
                mcp_handle_release(h);
                mcp_err_set(err, "IO_ERROR", "staging file create failed", 0, "not_applied");
                return -1;
            }
        }
        strncpy(h->mode, mode, sizeof(h->mode) - 1);
        strncpy(h->expected_etag, expected, sizeof(h->expected_etag) - 1);
        h->size = (uint32_t)size;
        strncpy(h->sha256, sha, 64);
        if (strcmp(mode, "patch") == 0) {
            const jfield *ranges = json_get(args, "ranges");
            if (!ranges || ranges->type != JV_ARR) {
                mcp_handle_release(h);
                mcp_err_set(err, "INVALID_ARGUMENT", "patch requires ranges", 0, "not_applied");
                return -1;
            }
            {
                /* Parse each range object with the JSON parser, bounded to that
                 * object. A strstr() scan ran past the object (a range missing
                 * "length" took the next range's) and read "\u0035" as 0. The
                 * object is large, so keep it off the worker stack. */
                static jobject item;
                static const char *range_keys[] = { "offset", "length" };
                const char *p = ranges->raw;
                int n = ranges->rawlen, i = 1;
                h->range_n = 0;
                while (i < n) {
                    int start, depth = 0, in_str = 0;
                    uint64_t offv = 0, lenv = 0;
                    while (i < n && (p[i] == ' ' || p[i] == ',' || p[i] == '\t' || p[i] == '\n' || p[i] == '\r')) i++;
                    if (i >= n || p[i] == ']') break;
                    if (p[i] != '{') {
                        mcp_handle_release(h);
                        mcp_err_set(err, "INVALID_ARGUMENT", "patch range must be an object", 0, "not_applied");
                        return -1;
                    }
                    if (h->range_n >= 16) {
                        mcp_handle_release(h);
                        mcp_err_set(err, "OUT_OF_RANGE", "too many patch ranges", 0, "not_applied");
                        return -1;
                    }
                    /* The array was validated by json_parse_object(); find the
                     * matching close brace, skipping string contents. */
                    for (start = i; i < n; i++) {
                        char c = p[i];
                        if (in_str) {
                            if (c == '\\') i++;
                            else if (c == '"') in_str = 0;
                        } else if (c == '"') in_str = 1;
                        else if (c == '{' || c == '[') depth++;
                        else if ((c == '}' || c == ']') && --depth == 0) { i++; break; }
                    }
                    if (depth != 0 ||
                        json_parse_object(p + start, i - start, &item, err) < 0 ||
                        json_reject_unknown(&item, range_keys, 2, err) < 0 ||
                        parse_u64s(&item, "offset", &offv, 1, err) < 0 ||
                        parse_u64s(&item, "length", &lenv, 1, err) < 0) {
                        mcp_handle_release(h);
                        if (depth != 0) mcp_err_set(err, "INVALID_ARGUMENT", "patch range not terminated", 0, "not_applied");
                        return -1;
                    }
                    if (lenv == 0 || offv > 0xfffffff0u || lenv > MCP_STAGE_MAX) {
                        mcp_handle_release(h);
                        mcp_err_set(err, "OUT_OF_RANGE", "patch range rejected", 0, "not_applied");
                        return -1;
                    }
                    h->range_off[h->range_n] = (uint32_t)offv;
                    h->range_len[h->range_n] = (uint32_t)lenv;
                    h->range_n++;
                }
            }
            if (h->range_n == 0) {
                mcp_handle_release(h);
                mcp_err_set(err, "INVALID_ARGUMENT", "patch ranges empty", 0, "not_applied");
                return -1;
            }
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"upload_id\":");
        put_handle_id(r, "up-", h);
        mcp_puts(r, ",\"bulk_handle\":");
        mcp_put_u32(r, h->id);
        mcp_puts(r, ",\"offset\":\"0\",\"quota\":");
        mcp_put_u32(r, strcmp(mode, "create") == 0 ? MCP_FILE_CREATE_MAX : MCP_FILE_STAGE_MAX);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_write_status") == 0) {
        char id[MCP_ID_MAX];
        mcp_handle *h;
        if (json_get_str(args, "upload_id", id, sizeof(id), 1, err) < 0) return -1;
        h = mcp_handle_find_str(id);
        if (!h || (h->kind != 2 && h->kind != 3)) {
            mcp_err_set(err, "STALE_HANDLE", "upload not found", 0, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"received\":");
        mcp_put_u32(r, h->received);
        mcp_puts(r, ",\"size\":");
        mcp_put_u32(r, h->size);
        mcp_puts(r, ",\"next_offset\":");
        mcp_put_u32(r, h->received);
        mcp_puts(r, ",\"state\":\"");
        mcp_puts(r, h->received == h->size ? "complete" : "staging");
        mcp_puts(r, "\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_write_commit") == 0) {
        char id[MCP_ID_MAX];
        char sha[65];
        char hex[65];
        char file_hex[65];
        char saved_mode[12];
        mcp_handle *h;
        char job[MCP_ID_MAX];
        uint8_t *finalb = NULL;
        uint32_t finaln = 0;
        uint32_t prior_size = 0, staged_size = 0, final_size = 0;
        uint64_t free_before = 0, free_after = 0, space_total = 0;
        int space_writable = 0, have_free_before = 0, have_free_after = 0, free_ok = 0;
        uint32_t space_gen = 0;
        if (json_get_str(args, "upload_id", id, sizeof(id), 1, err) < 0) return -1;
        if (json_get_str(args, "sha256", sha, sizeof(sha), 0, err) < 0) return -1;
        h = mcp_handle_find_str(id);
        if (!h || h->kind != 2) {
            mcp_err_set(err, "STALE_HANDLE", "upload not found", 0, "not_applied");
            return -1;
        }
        if (refuse_if_recording(err) < 0) return -1;
        if (h->expected_etag[0] && check_etag(h->path, h->expected_etag, err) < 0) return -1;
        if (h->received != h->size) {
            mcp_err_set(err, "INVALID_ARGUMENT", "upload incomplete", 0, "not_applied");
            return -1;
        }
        if (hash_file(h->stage_path, hex, &finaln, err) < 0) return -1;
        if (finaln != h->received) {
            mcp_err_set(err, "INVALID_ARGUMENT", "staging size mismatch", 0, "not_applied");
            return -1;
        }
        if ((sha[0] && strcmp(sha, hex) != 0) || (h->sha256[0] && strcmp(h->sha256, hex) != 0)) {
            mcp_err_set(err, "CHECKSUM_MISMATCH", "payload digest mismatch", 0, "not_applied");
            return -1;
        }
        if (strcmp(h->mode, "create") == 0 && plat_fs_exists(h->path)) {
            mcp_err_set(err, "CONFLICT", "file exists", 0, "not_applied");
            return -1;
        }
        if (strcmp(h->mode, "append") == 0 && !plat_fs_exists(h->path)) {
            mcp_err_set(err, "NOT_FOUND", "append target missing", 0, "not_applied");
            return -1;
        }
        {
            int was_dir = 0;
            uint32_t mt = 0, at = 0;
            if (plat_fs_exists(h->path) && stat_or_err(h->path, &was_dir, &prior_size, &mt, &at, err) < 0) return -1;
            if (was_dir) prior_size = 0;
            if (stat_or_err(h->stage_path, &was_dir, &staged_size, &mt, &at, err) < 0) return -1;
            if (was_dir) staged_size = 0;
            have_free_before = plat_fs_space(h->volume, &free_before, &space_total, &space_writable, &space_gen) == 0;
        }
        if (strcmp(h->mode, "append") == 0 && plat_fs_exists(h->path)) {
            uint32_t oldsz = 0, mt = 0, at = 0;
            int isd = 0;
            char combined[176];
            int cn = 0;
            if (stat_or_err(h->path, &isd, &oldsz, &mt, &at, err) < 0) return -1;
            (void)cn;
            if (isd) {
                mcp_err_set(err, "INVALID_ARGUMENT", "append target is a directory", 0, "not_applied");
                return -1;
            }
            /* Two 32-bit sizes: a target near 4 GiB would wrap the sum past the check. */
            if (oldsz > MCP_FILE_STAGE_MAX || h->received > MCP_FILE_STAGE_MAX - oldsz) {
                mcp_err_set(err, "QUOTA_EXCEEDED", "append result too large", 0, "not_applied");
                return -1;
            }
            stage_name(h->path, "NEW", combined, sizeof(combined));
            if (plat_fs_exists(combined)) plat_fs_remove(combined);
            if (plat_fs_write_all(combined, (const uint8_t *)"", 0) < 0 ||
                (oldsz && copy_chunks(h->path, combined, 0, oldsz, 0) < 0) ||
                (h->received && copy_chunks(h->stage_path, combined, 0, h->received, oldsz) < 0) ||
                staged_replace_file(h->path, combined, err) < 0) {
                plat_fs_remove(combined);
                if (!err->code[0]) mcp_err_set(err, "IO_ERROR", "append staging failed", 0, "not_applied");
                return -1;
            }
        } else if (strcmp(h->mode, "patch") == 0) {
            uint32_t oldsz = 0, mt = 0, at = 0, consumed = 0;
            int isd = 0, ri, rj;
            char combined[176];
            int cn = 0;
            (void)cn;
            if (stat_or_err(h->path, &isd, &oldsz, &mt, &at, err) < 0) return -1;
            if (isd) {
                mcp_err_set(err, "INVALID_ARGUMENT", "patch target is a directory", 0, "not_applied");
                return -1;
            }
            finaln = oldsz;
            for (ri = 0; ri < h->range_n; ri++) {
                uint64_t end = (uint64_t)h->range_off[ri] + (uint64_t)h->range_len[ri];
                if (h->range_off[ri] > oldsz || end < h->range_off[ri] || end > MCP_FILE_STAGE_MAX) {
                    mcp_err_set(err, "OUT_OF_RANGE", "patch range outside file", 0, "not_applied");
                    return -1;
                }
                for (rj = 0; rj < ri; rj++) {
                    uint32_t a0 = h->range_off[ri], a1 = h->range_off[ri] + h->range_len[ri];
                    uint32_t b0 = h->range_off[rj], b1 = h->range_off[rj] + h->range_len[rj];
                    if (a0 < b1 && b0 < a1) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "patch ranges overlap", 0, "not_applied");
                        return -1;
                    }
                }
                if (end > finaln) finaln = (uint32_t)end;
                consumed += h->range_len[ri];
            }
            if (consumed != h->received || finaln > MCP_FILE_STAGE_MAX) {
                mcp_err_set(err, "INVALID_ARGUMENT", "patch payload does not match ranges", 0, "not_applied");
                return -1;
            }
            stage_name(h->path, "NEW", combined, sizeof(combined));
            if (plat_fs_exists(combined)) plat_fs_remove(combined);
            if (plat_fs_write_all(combined, (const uint8_t *)"", 0) < 0 ||
                (oldsz && copy_chunks(h->path, combined, 0, oldsz, 0) < 0)) {
                plat_fs_remove(combined);
                mcp_err_set(err, "IO_ERROR", "patch staging failed", 0, "not_applied");
                return -1;
            }
            consumed = 0;
            for (ri = 0; ri < h->range_n; ri++) {
                if (copy_chunks(h->stage_path, combined, consumed, h->range_len[ri], h->range_off[ri]) < 0) {
                    plat_fs_remove(combined);
                    mcp_err_set(err, "IO_ERROR", "patch apply failed", 0, "not_applied");
                    return -1;
                }
                consumed += h->range_len[ri];
            }
            if (staged_replace_file(h->path, combined, err) < 0) {
                plat_fs_remove(combined);
                return -1;
            }
        } else {
            int put = staged_replace_file(h->path, h->stage_path, err);
            if (put == MCP_STAGE_USED) mcp_handle_release(h);
            if (put < 0) return -1;
        }
        (void)finalb;
        file_hex[0] = 0;
        saved_mode[0] = 0;
        strncpy(saved_mode, h->mode, sizeof(saved_mode) - 1);
        saved_mode[sizeof(saved_mode) - 1] = 0;
        if (hash_file(h->path, file_hex, &final_size, err) < 0) {
            mcp_handle_release(h);
            return -1;
        }
        {
            char saved_path[160];
            char saved_vol[4];
            int isd = 0;
            uint32_t mt = 0, at = 0;
            saved_path[0] = 0;
            saved_vol[0] = 0;
            strncpy(saved_path, h->path, sizeof(saved_path) - 1);
            strncpy(saved_vol, h->volume, sizeof(saved_vol) - 1);
            saved_path[sizeof(saved_path) - 1] = 0;
            saved_vol[sizeof(saved_vol) - 1] = 0;
            mcp_handle_release(h);
            if (plat_fs_stat(saved_path, &isd, &final_size, &mt, &at) != 0 || isd) final_size = 0;
            have_free_after = plat_fs_space(saved_vol, &free_after, &space_total, &space_writable, &space_gen) == 0;
            if (have_free_before && have_free_after &&
                free_after + final_size == free_before + prior_size + staged_size) free_ok = 1;
        }
        /* Append and patch publish a combined file; the staged digest covers only the new bytes. */
        if ((strcmp(saved_mode, "create") == 0 || strcmp(saved_mode, "replace") == 0) &&
            (!file_hex[0] || strcmp(file_hex, hex) != 0)) {
            mcp_bump_revision();
            mcp_err_set(err, "CHECKSUM_MISMATCH", "published file digest does not match the staged payload", 0, "unknown");
            return -1;
        }
        mcp_bump_revision();
        if (mcp_job_create("succeeded", hex, job) < 0) job[0] = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"sha256\":");
        mcp_put_json_str(r, hex);
        mcp_puts(r, ",\"file_sha256\":");
        mcp_put_json_str(r, file_hex);
        mcp_puts(r, ",\"previous_size\":");
        mcp_put_u64s(r, prior_size);
        mcp_puts(r, ",\"size\":");
        mcp_put_u64s(r, final_size);
        mcp_puts(r, ",\"free_before\":");
        if (have_free_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
        mcp_puts(r, ",\"free_after\":");
        if (have_free_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
        mcp_puts(r, ",\"free_space_check\":");
        mcp_put_json_str(r, free_ok ? "ok" : "inconclusive");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_write_abort") == 0) {
        char id[MCP_ID_MAX];
        mcp_handle *h;
        if (json_get_str(args, "upload_id", id, sizeof(id), 1, err) < 0) return -1;
        h = mcp_handle_find_str(id);
        if (!h || h->kind != 2) {
            mcp_err_set(err, "STALE_HANDLE", "upload not found", 0, "not_applied");
            return -1;
        }
        {
            uint32_t staged = 0, mt = 0, at = 0, gen = 0;
            uint64_t free_before = 0, free_after = 0, total = 0;
            int isd = 0, writable = 0, have_before, have_after, free_ok = 0;
            char vol[4];
            vol[0] = 0;
            strncpy(vol, h->volume, sizeof(vol) - 1);
            vol[sizeof(vol) - 1] = 0;
            {
                int src = plat_fs_stat(h->stage_path, &isd, &staged, &mt, &at);
                if (src == -2 || src < 0 || isd) staged = 0;
            }
            have_before = plat_fs_space(vol, &free_before, &total, &writable, &gen) == 0;
            mcp_handle_release(h);
            have_after = plat_fs_space(vol, &free_after, &total, &writable, &gen) == 0;
            if (have_before && have_after && free_after == free_before + staged) free_ok = 1;
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"aborted\":true,\"bytes_released\":");
            mcp_put_u64s(r, staged);
            mcp_puts(r, ",\"free_before\":");
            if (have_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_after\":");
            if (have_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_space_check\":");
            mcp_put_json_str(r, free_ok ? "ok" : "inconclusive");
            mcp_putc(r, '}');
        }
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_truncate") == 0) {
        uint64_t size = 0;
        char expected[129];
        uint32_t oldsz = 0, mt = 0, at = 0, got = 0, n;
        int isd = 0;
        uint8_t *buf;
        char job[MCP_ID_MAX];
        if (resolve(args, "volume", "path", volume, logical, native, 1, err) < 0) return -1;
        if (refuse_if_recording(err) < 0) return -1;
        if (parse_u64s(args, "size", &size, 1, err) < 0) return -1;
        if (json_get_str(args, "expected_etag", expected, sizeof(expected), 1, err) < 0) return -1;
        if (!expected[0]) {
            mcp_err_set(err, "INVALID_ARGUMENT", "expected_etag is required", 0, "not_applied");
            return -1;
        }
        if (check_etag(native, expected, err) < 0) return -1;
        if (size > MCP_STAGE_MAX) {
            mcp_err_set(err, "QUOTA_EXCEEDED", "truncate size exceeds limit", 0, "not_applied");
            return -1;
        }
        if (stat_or_err(native, &isd, &oldsz, &mt, &at, err) < 0) return -1;
        if (isd) {
            mcp_err_set(err, "INVALID_ARGUMENT", "truncate target is a directory", 0, "not_applied");
            return -1;
        }
        n = (uint32_t)size;
        buf = plat_alloc(n ? n : 1);
        if (!buf) {
            mcp_err_set(err, "QUOTA_EXCEEDED", "truncate buffer failed", 1, "not_applied");
            return -1;
        }
        memset(buf, 0, n);
        if (oldsz && n) {
            uint32_t copy = oldsz < n ? oldsz : n;
            if (plat_fs_read(native, 0, buf, copy, &got) < 0 || got != copy) {
                plat_free(buf);
                mcp_err_set(err, "IO_ERROR", "truncate source read failed", 1, "not_applied");
                return -1;
            }
        }
        {
            uint64_t free_before = 0, free_after = 0, total = 0;
            int writable = 0, have_before, have_after, free_ok = 0;
            uint32_t generation = 0;
            have_before = plat_fs_space(volume, &free_before, &total, &writable, &generation) == 0;
            if (staged_replace(native, buf, n, err) < 0) {
                plat_free(buf);
                return -1;
            }
            have_after = plat_fs_space(volume, &free_after, &total, &writable, &generation) == 0;
            if (have_before && have_after && free_after + n == free_before + oldsz) free_ok = 1;
            plat_free(buf);
            mcp_bump_revision();
            if (mcp_job_create("succeeded", logical, job) < 0) job[0] = 0;
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"job_id\":");
            mcp_put_job_id(r, job);
            mcp_puts(r, ",\"state\":\"succeeded\",\"size\":");
            mcp_put_u64s(r, size);
            mcp_puts(r, ",\"previous_size\":");
            mcp_put_u64s(r, oldsz);
            mcp_puts(r, ",\"free_before\":");
            if (have_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_after\":");
            if (have_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_space_check\":");
            mcp_put_json_str(r, free_ok ? "ok" : "inconclusive");
            mcp_putc(r, '}');
        }
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_rename") == 0) {
        char newp[MCP_PATH_MAX], newn[160], expected[129];
        int overwrite = 0;
        if (resolve(args, "volume", "path", volume, logical, native, 1, err) < 0) return -1;
        if (refuse_if_recording(err) < 0) return -1;
        if (json_get_str(args, "new_path", newp, sizeof(newp), 1, err) < 0) return -1;
        if (json_get_bool(args, "overwrite", &overwrite, 0, 0, err) < 0) return -1;
        if (json_get_str(args, "expected_etag", expected, sizeof(expected), 1, err) < 0) return -1;
        if (!expected[0]) {
            mcp_err_set(err, "INVALID_ARGUMENT", "expected_etag is required", 0, "not_applied");
            return -1;
        }
        if (mcp_path_normalize(volume, newp, newp, MCP_PATH_MAX, err) < 0) return -1;
        if (mcp_path_protected(newp)) {
            mcp_err_set(err, "PERMISSION_DENIED", "protected path", 0, "not_applied");
            return -1;
        }
        if (check_etag(native, expected, err) < 0) return -1;
        mcp_path_to_native(volume, newp, newn, sizeof(newn), err);
        if (!overwrite && plat_fs_exists(newn)) {
            mcp_err_set(err, "CONFLICT", "destination exists", 0, "not_applied");
            return -1;
        }
        {
            int src_dir = 0, dst_dir = 0;
            uint32_t src_size = 0, replaced = 0, mt = 0, at = 0, gen = 0;
            uint64_t free_before = 0, free_after = 0, total = 0;
            int writable = 0, have_before, have_after, free_ok = 0;
            if (stat_or_err(native, &src_dir, &src_size, &mt, &at, err) < 0) return -1;
            if (src_dir) src_size = 0;
            if (overwrite && plat_fs_exists(newn)) {
                if (stat_or_err(newn, &dst_dir, &replaced, &mt, &at, err) < 0) return -1;
                if (dst_dir) replaced = 0;
            }
            have_before = plat_fs_space(volume, &free_before, &total, &writable, &gen) == 0;
            if (overwrite && plat_fs_exists(newn)) {
                char bak[176];
                char jpath[40];
                if (preserve_dest(newn, bak, (int)sizeof(bak), jpath, (int)sizeof(jpath), err) < 0) return -1;
                if (preserved_interrupted(err) < 0) return -1;
                if (plat_fs_rename(native, newn) < 0)
                    return release_preserved(newn, bak, jpath, 1, err, "rename failed; destination kept", "not_applied");
                release_preserved(newn, bak, jpath, 0, err, "", "");
            } else if (plat_fs_rename(native, newn) < 0) {
                mcp_err_set(err, "IO_ERROR", "rename failed", 0, "unknown");
                return -1;
            }
            have_after = plat_fs_space(volume, &free_after, &total, &writable, &gen) == 0;
            if (have_before && have_after && free_after == free_before + replaced) free_ok = 1;
            mcp_bump_revision();
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"path\":");
            mcp_put_json_str(r, newp);
            mcp_puts(r, ",\"bytes\":");
            mcp_put_u64s(r, src_size);
            mcp_puts(r, ",\"replaced_bytes\":");
            mcp_put_u64s(r, replaced);
            mcp_puts(r, ",\"free_before\":");
            if (have_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_after\":");
            if (have_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_space_check\":");
            mcp_put_json_str(r, free_ok ? "ok" : "inconclusive");
            mcp_putc(r, '}');
            mcp_write_ok_suffix(r);
            return 0;
        }
    }
    if (strcmp(name, "fs_copy") == 0) {
        char sv[8], sp[MCP_PATH_MAX], sn[160], dv[8], dp[MCP_PATH_MAX], dn[160];
        int overwrite = 0;
        char job[MCP_ID_MAX];
        if (resolve(args, "src_volume", "src_path", sv, sp, sn, 0, err) < 0) return -1;
        if (resolve(args, "dst_volume", "dst_path", dv, dp, dn, 1, err) < 0) return -1;
        if (refuse_if_recording(err) < 0) return -1;
        if (json_get_bool(args, "overwrite", &overwrite, 0, 0, err) < 0) return -1;
        if (!overwrite && plat_fs_exists(dn)) {
            mcp_err_set(err, "CONFLICT", "destination exists", 0, "not_applied");
            return -1;
        }
        {
            int is_dir = 0;
            uint32_t size = 0, mt = 0, at = 0;
            int src = plat_fs_stat(sn, &is_dir, &size, &mt, &at);
            if (src == -2) {
                mcp_err_set(err, "OUT_OF_RANGE", "file exceeds 32-bit size", 0, "not_applied");
                return -1;
            }
            if (src == 0 && !is_dir && need_space(dv, (uint64_t)size + 4096u, err) < 0) return -1;
        }
        if (overwrite && plat_fs_exists(dn)) {
            char bak[176];
            char jpath[40];
            int is_dir = 0, dst_dir = 0;
            uint32_t size = 0, oldsz = 0, mt = 0, at = 0, gen = 0;
            uint64_t free_before = 0, free_after = 0, total = 0;
            int writable = 0, have_before, have_after, free_ok = 0;
            if (stat_or_err(sn, &is_dir, &size, &mt, &at, err) < 0) return -1;
            if (is_dir) size = 0;
            if (stat_or_err(dn, &dst_dir, &oldsz, &mt, &at, err) < 0) return -1;
            if (dst_dir) oldsz = 0;
            have_before = plat_fs_space(dv, &free_before, &total, &writable, &gen) == 0;
            if (preserve_dest(dn, bak, (int)sizeof(bak), jpath, (int)sizeof(jpath), err) < 0) return -1;
            if (preserved_interrupted(err) < 0) return -1;
            if (plat_fs_copy(sn, dn) < 0 || !files_match(sn, dn))
                return release_preserved(dn, bak, jpath, 1, err, "copy failed; destination kept", "not_applied");
            release_preserved(dn, bak, jpath, 0, err, "", "");
            have_after = plat_fs_space(dv, &free_after, &total, &writable, &gen) == 0;
            if (have_before && have_after && free_after + size == free_before + oldsz) free_ok = 1;
            mcp_bump_revision();
            if (mcp_job_create("succeeded", dp, job) < 0) job[0] = 0;
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"job_id\":");
            mcp_put_job_id(r, job);
            mcp_puts(r, ",\"state\":\"succeeded\",\"bytes\":");
            mcp_put_u64s(r, size);
            mcp_puts(r, ",\"replaced_bytes\":");
            mcp_put_u64s(r, oldsz);
            mcp_puts(r, ",\"free_before\":");
            if (have_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_after\":");
            if (have_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_space_check\":");
            mcp_put_json_str(r, free_ok ? "ok" : "inconclusive");
            mcp_putc(r, '}');
            mcp_write_ok_suffix(r);
            return 0;
        }
        {
            int is_dir = 0;
            uint32_t size = 0, mt = 0, at = 0, gen = 0;
            uint64_t free_before = 0, free_after = 0, total = 0;
            int writable = 0, have_before, have_after, free_ok = 0;
            if (stat_or_err(sn, &is_dir, &size, &mt, &at, err) < 0) return -1;
            if (is_dir) {
                mcp_err_set(err, "INVALID_ARGUMENT", "fs_copy copies a file, not a directory", 0, "not_applied");
                return -1;
            }
            have_before = plat_fs_space(dv, &free_before, &total, &writable, &gen) == 0;
            if (plat_fs_copy(sn, dn) < 0) {
                mcp_err_set(err, "IO_ERROR", "copy failed", 0, "unknown");
                return -1;
            }
            if (!files_match(sn, dn)) {
                plat_fs_remove(dn);
                mcp_err_set(err, "IO_ERROR", "copy verify failed", 0, "partially_applied");
                return -1;
            }
            have_after = plat_fs_space(dv, &free_after, &total, &writable, &gen) == 0;
            if (have_before && have_after && free_after + size == free_before) free_ok = 1;
            mcp_bump_revision();
            if (mcp_job_create("succeeded", dp, job) < 0) job[0] = 0;
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"job_id\":");
            mcp_put_job_id(r, job);
            mcp_puts(r, ",\"state\":\"succeeded\",\"bytes\":");
            mcp_put_u64s(r, size);
            mcp_puts(r, ",\"free_before\":");
            if (have_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_after\":");
            if (have_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_space_check\":");
            mcp_put_json_str(r, free_ok ? "ok" : "inconclusive");
            mcp_putc(r, '}');
        }
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_move") == 0) {
        char sv[8], sp[MCP_PATH_MAX], sn[160], dv[8], dp[MCP_PATH_MAX], dn[160], expected[129];
        int overwrite = 0;
        char job[MCP_ID_MAX];
        if (resolve(args, "src_volume", "src_path", sv, sp, sn, 1, err) < 0) return -1;
        if (resolve(args, "dst_volume", "dst_path", dv, dp, dn, 1, err) < 0) return -1;
        if (refuse_if_recording(err) < 0) return -1;
        if (json_get_bool(args, "overwrite", &overwrite, 0, 0, err) < 0) return -1;
        if (json_get_str(args, "expected_etag", expected, sizeof(expected), 1, err) < 0) return -1;
        if (!expected[0]) {
            mcp_err_set(err, "INVALID_ARGUMENT", "expected_etag is required", 0, "not_applied");
            return -1;
        }
        if (check_etag(sn, expected, err) < 0) return -1;
        if (!overwrite && plat_fs_exists(dn)) {
            mcp_err_set(err, "CONFLICT", "destination exists", 0, "not_applied");
            return -1;
        }
        if (strcmp(sv, dv) != 0) {
            int is_dir = 0;
            uint32_t size = 0, mt = 0, at = 0;
            int src = plat_fs_stat(sn, &is_dir, &size, &mt, &at);
            if (src == -2) {
                mcp_err_set(err, "OUT_OF_RANGE", "file exceeds 32-bit size", 0, "not_applied");
                return -1;
            }
            if (src == 0 && !is_dir && need_space(dv, (uint64_t)size + 4096u, err) < 0) return -1;
        }
        int same_volume = strcmp(sv, dv) == 0;
        int src_dir = 0;
        uint32_t move_size = 0, move_mt = 0, move_at = 0, move_gen = 0;
        uint64_t src_before = 0, dst_before = 0, src_after = 0, dst_after = 0, move_total = 0;
        int move_writable = 0, have_src_before = 0, have_dst_before = 0, have_src_after = 0, have_dst_after = 0, move_free_ok = 1;
        uint32_t replaced = 0;
        int dst_dir = 0;
        if (stat_or_err(sn, &src_dir, &move_size, &move_mt, &move_at, err) < 0) return -1;
        if (src_dir && !same_volume) {
            mcp_err_set(err, "INVALID_ARGUMENT", "cross-volume move copies a file, not a directory", 0, "not_applied");
            return -1;
        }
        if (src_dir) move_size = 0;
        if (overwrite && plat_fs_exists(dn)) {
            if (stat_or_err(dn, &dst_dir, &replaced, &move_mt, &move_at, err) < 0) return -1;
            if (dst_dir) replaced = 0;
        }
        have_src_before = plat_fs_space(sv, &src_before, &move_total, &move_writable, &move_gen) == 0;
        if (same_volume) {
            dst_before = src_before;
            have_dst_before = have_src_before;
        } else {
            have_dst_before = plat_fs_space(dv, &dst_before, &move_total, &move_writable, &move_gen) == 0;
        }
        if (same_volume) {
            if (overwrite && plat_fs_exists(dn)) {
                char bak[176];
                char jpath[40];
                if (preserve_dest(dn, bak, (int)sizeof(bak), jpath, (int)sizeof(jpath), err) < 0) return -1;
                if (preserved_interrupted(err) < 0) return -1;
                if (plat_fs_rename(sn, dn) < 0)
                    return release_preserved(dn, bak, jpath, 1, err, "move failed; destination kept", "not_applied");
                release_preserved(dn, bak, jpath, 0, err, "", "");
            } else if (plat_fs_rename(sn, dn) < 0) {
                mcp_err_set(err, "IO_ERROR", "move failed", 0, "unknown");
                return -1;
            }
        } else {
            char bak[176];
            char jpath[40];
            int had_dst = overwrite && plat_fs_exists(dn);
            jpath[0] = 0;
            /* Before the destination is moved aside: failing after it would
             * return with the user's file parked in /MCPSTG. */
            {
                int src_dir = 0;
                uint32_t src_sz = 0, src_mt = 0, src_at = 0;
                if (stat_or_err(sn, &src_dir, &src_sz, &src_mt, &src_at, err) < 0) return -1;
            }
            if (had_dst) {
                if (preserve_dest(dn, bak, (int)sizeof(bak), jpath, (int)sizeof(jpath), err) < 0) return -1;
                if (preserved_interrupted(err) < 0) return -1;
            }
            if (plat_fs_copy(sn, dn) < 0) {
                if (had_dst) return release_preserved(dn, bak, jpath, 1, err, "cross-volume copy failed", "partially_applied");
                mcp_err_set(err, "IO_ERROR", "cross-volume copy failed", 0, "partially_applied");
                return -1;
            }
            if (!files_match(sn, dn)) {
                if (had_dst) return release_preserved(dn, bak, jpath, 1, err, "cross-volume copy verify failed; source kept", "partially_applied");
                plat_fs_remove(dn);
                mcp_err_set(err, "IO_ERROR", "cross-volume copy verify failed; source kept", 0, "partially_applied");
                return -1;
            }
            if (had_dst) release_preserved(dn, bak, jpath, 0, err, "", "");
            if (plat_fs_remove(sn) < 0) {
                mcp_err_set(err, "PARTIAL", "copied but source remains", 0, "partially_applied");
                return -1;
            }
        }
        have_src_after = plat_fs_space(sv, &src_after, &move_total, &move_writable, &move_gen) == 0;
        if (same_volume) {
            dst_after = src_after;
            have_dst_after = have_src_after;
        } else {
            have_dst_after = plat_fs_space(dv, &dst_after, &move_total, &move_writable, &move_gen) == 0;
        }
        if (have_src_before && have_src_after && have_dst_before && have_dst_after) {
            if (same_volume) move_free_ok = src_after == src_before + replaced;
            else move_free_ok = src_after == src_before + move_size && dst_after + move_size == dst_before + replaced;
        }
        mcp_bump_revision();
        if (mcp_job_create("succeeded", dp, job) < 0) job[0] = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"bytes\":");
        mcp_put_u64s(r, move_size);
        mcp_puts(r, ",\"replaced_bytes\":");
        mcp_put_u64s(r, replaced);
        mcp_puts(r, ",\"same_volume\":");
        mcp_puts(r, same_volume ? "true" : "false");
        mcp_puts(r, ",\"src_free_before\":");
        if (have_src_before) mcp_put_u64s(r, src_before); else mcp_puts(r, "null");
        mcp_puts(r, ",\"src_free_after\":");
        if (have_src_after) mcp_put_u64s(r, src_after); else mcp_puts(r, "null");
        mcp_puts(r, ",\"dst_free_before\":");
        if (have_dst_before) mcp_put_u64s(r, dst_before); else mcp_puts(r, "null");
        mcp_puts(r, ",\"dst_free_after\":");
        if (have_dst_after) mcp_put_u64s(r, dst_after); else mcp_puts(r, "null");
        mcp_puts(r, ",\"free_space_check\":");
        mcp_put_json_str(r, move_free_ok ? "ok" : "inconclusive");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_delete") == 0) {
        char expected[129];
        int recursive = 0;
        char job[MCP_ID_MAX];
        int is_dir = 0;
        uint32_t size = 0, mt = 0, at = 0;
        if (resolve(args, "volume", "path", volume, logical, native, 1, err) < 0) return -1;
        if (refuse_if_recording(err) < 0) return -1;
        if (json_get_bool(args, "recursive", &recursive, 0, 0, err) < 0) return -1;
        if (json_get_str(args, "expected_etag", expected, sizeof(expected), 1, err) < 0) return -1;
        if (!expected[0]) {
            mcp_err_set(err, "INVALID_ARGUMENT", "expected_etag is required", 0, "not_applied");
            return -1;
        }
        if (check_etag(native, expected, err) < 0) return -1;
        if (stat_or_err(native, &is_dir, &size, &mt, &at, err) < 0) return -1;
        if (mcp_capture_busy) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "filesystem mutation refused while capture is active", 0, "not_applied");
            return -1;
        }
        if (is_dir && recursive) {
            int confirm = 0, nsteps = 0, files = 0, i, rc = -1;
            uint32_t bytes = 0;
            char (*steps)[176];
            if (json_get_bool(args, "confirm_plan", &confirm, 0, 0, err) < 0) return -1;
            /* Off the worker stack: the plan recursion already uses most of it. */
            steps = plat_alloc(MCP_DEL_STEPS * 176);
            if (!steps) {
                mcp_err_set(err, "QUOTA_EXCEEDED", "delete plan buffer could not be allocated", 1, "not_applied");
                return -1;
            }
            if (del_plan_tree(native, 0, &files, &bytes, steps, &nsteps, err) < 0) goto del_done;
            if (!confirm) {
                mcp_out plan;
                mcp_err_set(err, "APPROVAL_REQUIRED", "recursive delete requires confirm_plan", 0, "not_applied");
                mcp_out_init(&plan, err->details, (int)sizeof(err->details));
                mcp_puts(&plan, "{\"files\":");
                mcp_put_i32(&plan, files);
                mcp_puts(&plan, ",\"bytes\":");
                mcp_put_u64s(&plan, bytes);
                mcp_puts(&plan, ",\"step_count\":");
                mcp_put_i32(&plan, nsteps);
                mcp_puts(&plan, ",\"steps\":[");
                for (i = 0; i < nsteps; i++)
                    if (mcp_put_list_item(&plan, i, steps[i], 32) < 0) break;
                mcp_puts(&plan, i < nsteps ? "],\"steps_truncated\":true}" : "]}");
                goto del_done;
            }
            for (i = 0; i < nsteps; i++) {
                if (plat_fs_remove(steps[i]) < 0) {
                    mcp_err_set(err, i ? "PARTIAL" : "IO_ERROR",
                                i ? "some paths were removed; the delete plan stopped" : "delete plan failed on the first path",
                                0, i ? "partially_applied" : "not_applied");
                    if (i) {
                        mcp_out d;
                        int k;
                        mcp_out_init(&d, err->details, (int)sizeof(err->details));
                        mcp_puts(&d, "{\"removed_count\":");
                        mcp_put_i32(&d, i);
                        mcp_puts(&d, ",\"removed\":[");
                        for (k = 0; k < i; k++)
                            if (mcp_put_list_item(&d, k, steps[k], 32) < 0) break;
                        mcp_puts(&d, k < i ? "],\"removed_truncated\":true}" : "]}");
                    }
                    goto del_done;
                }
            }
            mcp_bump_revision();
            if (mcp_job_create("succeeded", logical, job) < 0) job[0] = 0;
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"job_id\":");
            mcp_put_job_id(r, job);
            mcp_puts(r, ",\"state\":\"succeeded\",\"affected\":");
            mcp_put_i32(r, nsteps);
            mcp_puts(r, ",\"files\":");
            mcp_put_i32(r, files);
            mcp_puts(r, ",\"bytes\":");
            mcp_put_u64s(r, bytes);
            mcp_puts(r, ",\"directory_removed\":true}");
            mcp_write_ok_suffix(r);
            rc = 0;
del_done:
            plat_free(steps);
            return rc;
        }
        if (is_dir) {
            char nm[128];
            int child_dir = 0;
            uint32_t csz = 0, cmt = 0;
            int erc = plat_fs_list(native, 0, nm, (int)sizeof(nm), &child_dir, &csz, &cmt);
            if (erc < 0) {
                mcp_err_set(err, "OUT_OF_RANGE", "directory entry name exceeds list buffer", 0, "not_applied");
                return -1;
            }
            if (erc > 0) {
                mcp_err_set(err, "CONFLICT", "directory is not empty", 0, "not_applied");
                return -1;
            }
        }
        {
            uint64_t free_before = 0, free_after = 0, total = 0;
            int writable = 0, have_free_before, have_free_after, free_ok = 0;
            uint32_t generation = 0;
            have_free_before = plat_fs_space(volume, &free_before, &total, &writable, &generation) == 0;
            if (plat_fs_remove(native) < 0) {
                mcp_err_set(err, "IO_ERROR", is_dir ? "empty directory delete failed" : "delete failed", 0, "unknown");
                return -1;
            }
            have_free_after = plat_fs_space(volume, &free_after, &total, &writable, &generation) == 0;
            if (!is_dir && have_free_before && have_free_after && free_after == free_before + size) free_ok = 1;
            mcp_bump_revision();
            if (mcp_job_create("succeeded", logical, job) < 0) job[0] = 0;
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"job_id\":");
            mcp_put_job_id(r, job);
            mcp_puts(r, ",\"state\":\"succeeded\",\"affected\":1,\"bytes\":");
            if (is_dir) mcp_puts(r, "null"); else mcp_put_u64s(r, size);
            mcp_puts(r, ",\"free_before\":");
            if (have_free_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_after\":");
            if (have_free_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
            if (!is_dir) {
                mcp_puts(r, ",\"free_space_check\":");
                mcp_put_json_str(r, free_ok ? "ok" : "inconclusive");
            }
            mcp_putc(r, '}');
        }
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_hash") == 0) {
        char alg[16], expected[129], hex[65], job[MCP_ID_MAX];
        uint32_t size = 0;
        if (resolve(args, "volume", "path", volume, logical, native, 0, err) < 0) return -1;
        if (json_get_str(args, "algorithm", alg, sizeof(alg), 1, err) < 0) return -1;
        if (json_get_str(args, "expected_etag", expected, sizeof(expected), 0, err) < 0) return -1;
        if (check_etag(native, expected, err) < 0) return -1;
        if (hash_file(native, hex, &size, err) < 0) return -1;
        if (mcp_job_create("succeeded", hex, job) < 0) job[0] = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"digest\":");
        mcp_put_json_str(r, hex);
        mcp_puts(r, ",\"size\":");
        mcp_put_u64s(r, size);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "fs_transfer_close") == 0) {
        char id[MCP_ID_MAX];
        mcp_handle *h;
        if (json_get_str(args, "object_id", id, sizeof(id), 1, err) < 0) return -1;
        h = mcp_handle_find_str(id);
        if (!h) {
            mcp_err_set(err, "STALE_HANDLE", "object not found", 0, "not_applied");
            return -1;
        }
        if (h->kind != 1 && h->kind != 4 && h->kind != 5) {
            mcp_err_set(err, "INVALID_ARGUMENT", "object_id is not a read handle", 0, "not_applied");
            return -1;
        }
        {
            uint32_t released = 0, mt = 0, at = 0, gen = 0;
            uint64_t free_before = 0, free_after = 0, total = 0;
            int isd = 0, writable = 0, have_before = 0, have_after = 0, free_ok = 0;
            char vol[4];
            vol[0] = 0;
            strncpy(vol, h->volume, sizeof(vol) - 1);
            vol[sizeof(vol) - 1] = 0;
            if (h->stage_path[0] && plat_fs_stat(h->stage_path, &isd, &released, &mt, &at) == 0 && isd)
                released = 0;
            have_before = plat_fs_space(vol, &free_before, &total, &writable, &gen) == 0;
            mcp_handle_release(h);
            have_after = plat_fs_space(vol, &free_after, &total, &writable, &gen) == 0;
            if (have_before && have_after && free_after == free_before + released) free_ok = 1;
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"closed\":true,\"bytes_released\":");
            mcp_put_u64s(r, released);
            mcp_puts(r, ",\"free_before\":");
            if (have_before) mcp_put_u64s(r, free_before); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_after\":");
            if (have_after) mcp_put_u64s(r, free_after); else mcp_puts(r, "null");
            mcp_puts(r, ",\"free_space_check\":");
            mcp_put_json_str(r, free_ok ? "ok" : "inconclusive");
            mcp_putc(r, '}');
            mcp_write_ok_suffix(r);
            return 0;
        }
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown filesystem tool", 0, "not_applied");
    return -1;
}
