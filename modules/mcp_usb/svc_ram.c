#include "mcp_priv.h"

#define MAIN_RAM "ram-main"

static mcp_ram *ram_find(uint32_t id, uint32_t gen, mcp_err *err)
{
    int i;
    for (i = 0; i < MCP_RAM_OBJS; i++) {
        if (mcp_rams[i].used && mcp_rams[i].id == id) {
            if (mcp_rams[i].generation != gen) {
                mcp_err_set(err, "STALE_HANDLE", "RAM generation mismatch", 0, "not_applied");
                return NULL;
            }
            return &mcp_rams[i];
        }
    }
    mcp_err_set(err, "STALE_HANDLE", "RAM object not found", 0, "not_applied");
    return NULL;
}

static mcp_ram *ram_from_str(const char *s, mcp_err *err)
{
    uint32_t id = 0, gen = 0;
    if (mcp_id_parse(s, "ram-", &id, &gen) < 0) {
        mcp_err_set(err, "INVALID_ARGUMENT", "invalid object_id", 0, "not_applied");
        return NULL;
    }
    return ram_find(id, gen, err);
}

static uint32_t ram_used_bytes(void)
{
    uint32_t n = 0;
    int i;
    for (i = 0; i < MCP_RAM_OBJS; i++)
        if (mcp_rams[i].used) n += mcp_rams[i].size;
    return n;
}

int mcp_svc_ram(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strcmp(name, "ram_info") == 0) {
        int count = 0, i;
        for (i = 0; i < MCP_RAM_OBJS; i++) if (mcp_rams[i].used) count++;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"budget\":");
        mcp_put_u32(r, MCP_RAM_ALL);
        mcp_puts(r, ",\"individual_limit\":");
        mcp_put_u32(r, MCP_RAM_ONE);
        mcp_puts(r, ",\"allocation_count\":");
        mcp_put_i32(r, count);
        mcp_puts(r, ",\"used_bytes\":");
        mcp_put_u32(r, ram_used_bytes());
        mcp_puts(r, ",\"free_heap\":");
        mcp_put_i32(r, plat_free_mem());
        {
            uint32_t pool = 0;
            const char *why = NULL;
            int quality = 0;
            plat_shoot_pool(&pool, &why, &quality);
            mcp_puts(r, ",\"shoot_pool_free\":");
            if (why) mcp_puts(r, "null");
            else mcp_put_u32(r, pool);
            mcp_puts(r, ",\"shoot_pool_reason\":");
            if (why) mcp_put_json_str(r, why);
            else mcp_puts(r, "null");
            mcp_puts(r, ",\"picture_quality\":");
            mcp_put_i32(r, quality);
        }
        mcp_puts(r, ",\"regions\":\"allowlist-only\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ram_alloc") == 0) {
        uint32_t size = 0, align = 4;
        int zero = 1;
        char label[24];
        int i;
        if (json_get_u32(args, "size", &size, 1, err) < 0) return -1;
        if (json_get_u32(args, "alignment", &align, 0, err) < 0) return -1;
        if (json_get_bool(args, "zero", &zero, 0, 1, err) < 0) return -1;
        if (json_get_str(args, "label", label, sizeof(label), 0, err) < 0) return -1;
        if (align && (align & (align - 1)) != 0) {
            mcp_err_set(err, "INVALID_ARGUMENT", "alignment must be a power of two", 0, "not_applied");
            return -1;
        }
        if (align > 4096) {
            mcp_err_set(err, "OUT_OF_RANGE", "alignment exceeds 4096", 0, "not_applied");
            return -1;
        }
        if (size == 0 || size > MCP_RAM_ONE) {
            mcp_err_set(err, "OUT_OF_RANGE", "allocation size rejected", 0, "not_applied");
            return -1;
        }
        if (ram_used_bytes() + size > MCP_RAM_ALL) {
            mcp_err_set(err, "QUOTA_EXCEEDED", "owned RAM budget exceeded", 0, "not_applied");
            return -1;
        }
        if (!zero) {
            mcp_err_set(err, "INVALID_ARGUMENT", "zero initialization is mandatory", 0, "not_applied");
            return -1;
        }
        for (i = 0; i < MCP_RAM_OBJS; i++) {
            if (!mcp_rams[i].used) {
                uint32_t want = align ? align : 4;
                uint8_t *raw = plat_alloc(size + want);
                uint8_t *p;
                char id[MCP_ID_MAX];
                if (!raw) {
                    mcp_err_set(err, "QUOTA_EXCEEDED", "allocator failed", 1, "not_applied");
                    return -1;
                }
                p = raw;
                if (want > 1) {
                    uintptr_t addr = ((uintptr_t)raw + want - 1u) & ~(uintptr_t)(want - 1u);
                    p = (uint8_t *)addr;
                }
                memset(raw, 0, size + want);
                memset(p, 0, size);
                memset(&mcp_rams[i], 0, sizeof(mcp_rams[i]));
                mcp_rams[i].used = 1;
                mcp_rams[i].id = mcp_alloc_id();
                mcp_rams[i].generation = 1;
                mcp_rams[i].size = size;
                mcp_rams[i].align = align ? align : 4;
                mcp_rams[i].data = p;
                mcp_rams[i].raw = raw;
                strncpy(mcp_rams[i].label, label, sizeof(mcp_rams[i].label) - 1);
                mcp_id_from_u32(id, "ram-", mcp_rams[i].id, mcp_rams[i].generation);
                mcp_write_ok_prefix(r);
                mcp_puts(r, "{\"object_id\":");
                mcp_put_json_str(r, id);
                mcp_puts(r, ",\"size\":");
                mcp_put_u32(r, size);
                mcp_puts(r, ",\"alignment\":");
                mcp_put_u32(r, mcp_rams[i].align);
                mcp_putc(r, '}');
                mcp_write_ok_suffix(r);
                return 0;
            }
        }
        mcp_err_set(err, "QUOTA_EXCEEDED", "too many owned allocations", 0, "not_applied");
        return -1;
    }
    if (strcmp(name, "ram_list") == 0) {
        int i, first = 1, emitted = 0;
        uint32_t skip = 0, seen = 0;
        int32_t limit = 32;
        char cursor[32];
        if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        if (json_get_i32(args, "limit", &limit, 0, err) < 0) return -1;
        {
            uint32_t start_u = 0;
            if (mcp_cursor_u32(cursor, 0xffffffffu, &start_u, err) < 0) return -1;
            skip = start_u;
        }
        if (limit <= 0 || limit > 32) limit = 32;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"objects\":[");
        for (i = 0; i < MCP_RAM_OBJS; i++) {
            char id[MCP_ID_MAX];
            if (!mcp_rams[i].used) continue;
            if (seen++ < skip) continue;
            if (emitted >= limit) break;
            if (!first) mcp_putc(r, ',');
            first = 0;
            emitted++;
            mcp_id_from_u32(id, "ram-", mcp_rams[i].id, mcp_rams[i].generation);
            mcp_puts(r, "{\"object_id\":");
            mcp_put_json_str(r, id);
            mcp_puts(r, ",\"size\":");
            mcp_put_u32(r, mcp_rams[i].size);
            mcp_puts(r, ",\"generation\":");
            mcp_put_u32(r, mcp_rams[i].generation);
            mcp_puts(r, ",\"label\":");
            mcp_put_json_str(r, mcp_rams[i].label);
            mcp_putc(r, '}');
        }
        mcp_puts(r, "],\"next_cursor\":");
        if (emitted >= limit) {
            char cbuf[16];
            mcp_out co;
            mcp_out_init(&co, cbuf, sizeof(cbuf));
            mcp_put_u32(&co, skip + (uint32_t)emitted);
            mcp_put_json_str(r, cbuf);
        } else mcp_puts(r, "null");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ram_read") == 0) {
        char oid[MCP_ID_MAX];
        uint32_t offset = 0, length = 0;
        mcp_ram *m;
        char hexdigest[65];
        if (json_get_str(args, "object_id", oid, sizeof(oid), 1, err) < 0) return -1;
        if (json_get_u32(args, "offset", &offset, 1, err) < 0) return -1;
        if (json_get_u32(args, "length", &length, 1, err) < 0) return -1;
        m = ram_from_str(oid, err);
        if (!m) return -1;
        if (length == 0 || offset > m->size || length > m->size - offset) {
            mcp_err_set(err, "OUT_OF_RANGE", "RAM read out of range", 0, "not_applied");
            return -1;
        }
        sha256_hex(m->data + offset, length, hexdigest);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"checksum\":");
        mcp_put_json_str(r, hexdigest);
        mcp_puts(r, ",\"length\":");
        mcp_put_u32(r, length);
        if (length <= 128) {
            mcp_puts(r, ",\"hex\":");
            mcp_put_hex(r, m->data + offset, (int)length);
        } else {
            mcp_handle *h = mcp_handle_alloc(1);
            if (!h) {
                mcp_err_set(err, "QUOTA_EXCEEDED", "no free handles or transfer memory", 1, "not_applied");
                return -1;
            }
            h->ram_id = m->id;
            h->ram_gen = m->generation;
            h->offset = offset;
            h->size = length;
            mcp_puts(r, ",\"object_id\":");
            {
                char hid[MCP_ID_MAX];
                mcp_id_from_u32(hid, "obj-", h->id, h->generation);
                mcp_put_json_str(r, hid);
            }
            mcp_puts(r, ",\"handle_size\":");
            mcp_put_u32(r, length);
            mcp_puts(r, ",\"bulk_handle\":");
            mcp_put_u32(r, h->id);
        }
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ram_write_begin") == 0) {
        char oid[MCP_ID_MAX];
        uint32_t offset = 0, length = 0;
        mcp_ram *m;
        mcp_handle *h;
        if (json_get_str(args, "object_id", oid, sizeof(oid), 1, err) < 0) return -1;
        if (json_get_u32(args, "offset", &offset, 1, err) < 0) return -1;
        if (json_get_u32(args, "length", &length, 1, err) < 0) return -1;
        m = ram_from_str(oid, err);
        if (!m) return -1;
        if (length == 0 || length > MCP_STAGE_MAX || offset > m->size || length > m->size - offset) {
            mcp_err_set(err, "OUT_OF_RANGE", "RAM write out of range", 0, "not_applied");
            return -1;
        }
        {
            char expected[65], actual[65];
            if (json_get_str(args, "expected_digest", expected, sizeof(expected), 0, err) < 0) return -1;
            if (expected[0]) {
                sha256_hex(m->data + offset, length, actual);
                if (strcmp(expected, actual) != 0) {
                    mcp_err_set(err, "CONFLICT", "expected_digest does not match current bytes", 0, "not_applied");
                    return -1;
                }
            }
        }
        h = mcp_handle_alloc(3);
        if (!h) {
            mcp_err_set(err, "QUOTA_EXCEEDED", "no free handles or transfer memory", 1, "not_applied");
            return -1;
        }
        if (mcp_handle_ensure_blob(h, length) < 0) {
            mcp_handle_release(h);
            mcp_err_set(err, "QUOTA_EXCEEDED", "RAM upload staging allocation failed", 1, "not_applied");
            return -1;
        }
        h->ram_id = m->id;
        h->ram_gen = m->generation;
        h->offset = offset;
        h->size = length;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"upload_id\":");
        {
            char hid[MCP_ID_MAX];
            mcp_id_from_u32(hid, "up-", h->id, h->generation);
            mcp_put_json_str(r, hid);
        }
        mcp_puts(r, ",\"bulk_handle\":");
        mcp_put_u32(r, h->id);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ram_write_commit") == 0) {
        char uid[MCP_ID_MAX], sha[65], hex[65];
        mcp_handle *h;
        mcp_ram *m;
        if (json_get_str(args, "upload_id", uid, sizeof(uid), 1, err) < 0) return -1;
        if (json_get_str(args, "sha256", sha, sizeof(sha), 1, err) < 0) return -1;
        h = mcp_handle_find_str(uid);
        if (!h || h->kind != 3) {
            mcp_err_set(err, "STALE_HANDLE", "upload not found", 0, "not_applied");
            return -1;
        }
        if (h->received != h->size) {
            mcp_err_set(err, "INVALID_ARGUMENT", "upload incomplete", 0, "not_applied");
            return -1;
        }
        sha256_hex(h->blob, h->received, hex);
        if (strcmp(hex, sha) != 0) {
            mcp_err_set(err, "CHECKSUM_MISMATCH", "staged digest mismatch", 0, "not_applied");
            return -1;
        }
        m = ram_find(h->ram_id, h->ram_gen, err);
        if (!m) {
            mcp_handle_release(h);
            return -1;
        }
        memcpy(m->data + h->offset, h->blob, h->received);
        m->generation++;
        sha256_hex(m->data + h->offset, h->received, hex);
        {
            uint32_t written = h->received;
            mcp_handle_release(h);
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"bytes_written\":");
            mcp_put_u32(r, written);
        }
        mcp_puts(r, ",\"readback\":");
        mcp_put_json_str(r, hex);
        mcp_puts(r, ",\"generation\":");
        mcp_put_u32(r, m->generation);
        mcp_puts(r, ",\"object_id\":");
        {
            char oid[MCP_ID_MAX];
            mcp_id_from_u32(oid, "ram-", m->id, m->generation);
            mcp_put_json_str(r, oid);
        }
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ram_write_abort") == 0) {
        char uid[MCP_ID_MAX];
        mcp_handle *h;
        if (json_get_str(args, "upload_id", uid, sizeof(uid), 1, err) < 0) return -1;
        h = mcp_handle_find_str(uid);
        if (!h || h->kind != 3) {
            mcp_err_set(err, "STALE_HANDLE", "upload not found", 0, "not_applied");
            return -1;
        }
        mcp_handle_release(h);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"aborted\":true}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ram_resize") == 0) {
        char oid[MCP_ID_MAX];
        uint32_t new_size = 0;
        int zero_extend = 1;
        mcp_ram *m;
        uint8_t *p;
        uint32_t copy;
        char id[MCP_ID_MAX];
        if (json_get_str(args, "object_id", oid, sizeof(oid), 1, err) < 0) return -1;
        if (json_get_u32(args, "new_size", &new_size, 1, err) < 0) return -1;
        if (json_get_bool(args, "zero_extend", &zero_extend, 0, 1, err) < 0) return -1;
        m = ram_from_str(oid, err);
        if (!m) return -1;
        {
            int hi;
            for (hi = 0; hi < MCP_HANDLES; hi++) {
                if (mcp_handles[hi].used && mcp_handles[hi].ram_id == m->id) {
                    mcp_err_set(err, "BUSY", "RAM object has open handles", 1, "not_applied");
                    return -1;
                }
            }
        }
        if (new_size == 0 || new_size > MCP_RAM_ONE) {
            mcp_err_set(err, "OUT_OF_RANGE", "resize rejected", 0, "not_applied");
            return -1;
        }
        if (ram_used_bytes() - m->size + new_size > MCP_RAM_ALL) {
            mcp_err_set(err, "QUOTA_EXCEEDED", "owned RAM budget exceeded", 0, "not_applied");
            return -1;
        }
        {
            uint32_t align = m->align ? m->align : 1;
            uint8_t *raw = plat_alloc(new_size + align);
            if (!raw) {
                mcp_err_set(err, "QUOTA_EXCEEDED", "resize allocation failed", 1, "not_applied");
                return -1;
            }
            p = raw;
            if (align > 1) {
                uintptr_t addr = (uintptr_t)raw;
                uintptr_t aligned = (addr + align - 1u) & ~(uintptr_t)(align - 1u);
                p = (uint8_t *)aligned;
            }
            memset(p, 0, new_size);
            copy = m->size < new_size ? m->size : new_size;
            memcpy(p, m->data, copy);
            memset(m->data, 0, m->size);
            plat_free(m->raw ? m->raw : m->data);
            m->data = p;
            m->raw = raw;
        }
        m->size = new_size;
        m->generation++;
        mcp_id_from_u32(id, "ram-", m->id, m->generation);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"object_id\":");
        mcp_put_json_str(r, id);
        mcp_puts(r, ",\"generation\":");
        mcp_put_u32(r, m->generation);
        mcp_puts(r, ",\"size\":");
        mcp_put_u32(r, m->size);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ram_zero") == 0) {
        char oid[MCP_ID_MAX];
        uint32_t offset = 0, length = 0;
        mcp_ram *m;
        char id[MCP_ID_MAX];
        if (json_get_str(args, "object_id", oid, sizeof(oid), 1, err) < 0) return -1;
        if (json_get_u32(args, "offset", &offset, 1, err) < 0) return -1;
        if (json_get_u32(args, "length", &length, 1, err) < 0) return -1;
        m = ram_from_str(oid, err);
        if (!m) return -1;
        if (length == 0 || offset > m->size || length > m->size - offset) {
            mcp_err_set(err, "OUT_OF_RANGE", "RAM zero out of range", 0, "not_applied");
            return -1;
        }
        memset(m->data + offset, 0, length);
        m->generation++;
        mcp_id_from_u32(id, "ram-", m->id, m->generation);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"bytes_cleared\":");
        mcp_put_u32(r, length);
        mcp_puts(r, ",\"generation\":");
        mcp_put_u32(r, m->generation);
        mcp_puts(r, ",\"object_id\":");
        mcp_put_json_str(r, id);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ram_free") == 0) {
        char oid[MCP_ID_MAX];
        mcp_ram *m;
        if (json_get_str(args, "object_id", oid, sizeof(oid), 1, err) < 0) return -1;
        m = ram_from_str(oid, err);
        if (!m) return -1;
        {
            int hi;
            for (hi = 0; hi < MCP_HANDLES; hi++) {
                if (mcp_handles[hi].used && mcp_handles[hi].ram_id == m->id) {
                    mcp_err_set(err, "BUSY", "RAM object still has open handles", 1, "not_applied");
                    return -1;
                }
            }
        }
        memset(m->data, 0, m->size);
        plat_free(m->raw ? m->raw : m->data);
        memset(m, 0, sizeof(*m));
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"freed\":true}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ram_regions") == 0) {
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"regions\":[{\"region_id\":\"" MAIN_RAM "\",\"name\":\"camera RAM\",\"first\":16384,\"access\":\"read\",\"max_length\":256}],\"next_cursor\":null}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ram_region_read") == 0) {
        char region[MCP_ID_MAX];
        uint32_t offset = 0, length = 0;
        const uint8_t *from;
        uint8_t copy[256];
        if (json_get_str(args, "region_id", region, sizeof(region), 1, err) < 0) return -1;
        if (json_get_u32(args, "offset", &offset, 1, err) < 0) return -1;
        if (json_get_u32(args, "length", &length, 1, err) < 0) return -1;
        if (strcmp(region, MAIN_RAM) != 0) {
            mcp_err_set(err, "NOT_FOUND", "unknown region, see ram_regions", 0, "not_applied");
            return -1;
        }
        if (!length || length > sizeof(copy) || !(from = plat_main_ram(offset, length))) {
            mcp_err_set(err, "OUT_OF_RANGE", "1 to 256 bytes from 0x4000 to the end of RAM", 0, "not_applied");
            return -1;
        }
        memcpy(copy, from, length);
        mcp_hide_grant_key(copy, from, length);
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"offset\":");
        mcp_put_u32(r, offset);
        mcp_puts(r, ",\"length\":");
        mcp_put_u32(r, length);
        mcp_puts(r, ",\"hex\":");
        mcp_put_hex(r, copy, (int)length);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ram_region_write") == 0 || strcmp(name, "ram_dump") == 0) {
        mcp_err_set(err, "UNSUPPORTED", "existing RAM region access requires a validated firmware map", 0, "not_applied");
        return -1;
    }
    if (strcmp(name, "ram_execute") == 0) {
        mcp_err_set(err, "UNSUPPORTED", "no validated execute trampoline for owned or firmware RAM", 0, "not_applied");
        return -1;
    }
    if (strncmp(name, "cpu_regs_", 9) == 0 || strncmp(name, "sensor_regs_", 12) == 0) {
        const char *why = mcp_common_unavailable(name);
        mcp_err_set(err, "UNSUPPORTED", why && why[0] ? why : "hardware register path not available", 0, "not_applied");
        return -1;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown RAM tool", 0, "not_applied");
    return -1;
}
