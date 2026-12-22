#include "mcp_priv.h"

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
        uint32_t expect = 0;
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
        if (expect == 0 || expect > MCP_STAGE_MAX) {
            mcp_err_set(err, expect == 0 ? "OUT_OF_RANGE" : "QUOTA_EXCEEDED",
                        expect == 0 ? "update size must be greater than zero" : "update staging exceeds limit",
                        0, "not_applied");
            return -1;
        }
        uint8_t *staging;
        /* A new update replaces an older one; free it first so both payloads
         * never sit in RAM together. */
        if (mcp_update_used) {
            int hi;
            for (hi = 0; hi < MCP_HANDLES; hi++) {
                if (mcp_handles[hi].used && strcmp(mcp_handles[hi].mode, "update") == 0)
                    mcp_handle_release(&mcp_handles[hi]);
            }
            mcp_update_used = 0;
            mcp_update_bytes = 0;
            if (strcmp(mcp_update_state, "STAGING") == 0 || strcmp(mcp_update_state, "VERIFIED") == 0)
                strncpy(mcp_update_state, "ABORTED", sizeof(mcp_update_state) - 1);
        }
        staging = plat_alloc(expect);
        if (!staging) {
            mcp_err_set(err, "QUOTA_EXCEEDED", "update staging allocation failed", 1, "not_applied");
            return -1;
        }
        h = mcp_handle_alloc(2);
        if (!h) {
            plat_free(staging);
            mcp_err_set(err, "QUOTA_EXCEEDED", "no free handles or transfer memory", 1, "not_applied");
            return -1;
        }
        h->blob = staging;
        h->blob_cap = expect;
        h->size = expect;
        h->offset = expect;
        strncpy(h->mode, "update", sizeof(h->mode) - 1);
        mcp_update_used = 1;
        mcp_id_from_u32(mcp_update_id, "upd-", mcp_alloc_id(), 1);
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
        mcp_puts(r, strcmp(mcp_update_state, "VERIFIED") == 0 || strcmp(mcp_update_state, "INSTALLED_PENDING_BOOT") == 0 ||
                    strcmp(mcp_update_state, "BOOT_CONFIRMED") == 0 ? "true" : "false");
        mcp_puts(r, ",\"recovery\":");
        mcp_puts(r, strcmp(mcp_update_state, "RECOVERY_REQUIRED") == 0 ? "true" : "false");
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_update_verify") == 0) {
        char job[MCP_ID_MAX];
        char uid[MCP_ID_MAX];
        mcp_handle *h = NULL;
        int hi;
        if (json_get_str(args, "update_id", uid, sizeof(uid), 1, err) < 0) return -1;
        if (!mcp_update_used || strcmp(uid, mcp_update_id) != 0) {
            mcp_err_set(err, "NOT_FOUND", "no staged update", 0, "not_applied");
            return -1;
        }
        if (!plat_is_fake()) {
            mcp_err_set(err, "UNSUPPORTED", "update verify requires a validated package format", 0, "not_applied");
            return -1;
        }
        for (hi = 0; hi < MCP_HANDLES; hi++) {
            if (mcp_handles[hi].used && strcmp(mcp_handles[hi].mode, "update") == 0) {
                h = &mcp_handles[hi];
                break;
            }
        }
        if (!h || h->received == 0) {
            strncpy(mcp_update_state, "STAGING", sizeof(mcp_update_state) - 1);
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "update payload has not been received", 0, "not_applied");
            return -1;
        }
        if (h->received != h->offset) {
            strncpy(mcp_update_state, "STAGING", sizeof(mcp_update_state) - 1);
            mcp_err_set(err, "CONFLICT", "update payload is incomplete", 0, "not_applied");
            return -1;
        }
        strncpy(mcp_update_state, "VERIFIED", sizeof(mcp_update_state) - 1);
        sha256_hex(h->blob, h->received, mcp_update_plan);
        if (mcp_job_create("succeeded", mcp_update_plan, job) < 0) job[0] = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"plan_digest\":");
        mcp_put_json_str(r, mcp_update_plan);
        mcp_puts(r, ",\"signature\":\"operator-local\",\"trust\":\"hash is integrity only\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_update_commit") == 0) {
        char digest[65];
        char uid[MCP_ID_MAX];
        if (json_get_str(args, "update_id", uid, sizeof(uid), 0, err) < 0) return -1;
        if (uid[0] && strcmp(uid, mcp_update_id) != 0) {
            mcp_err_set(err, "NOT_FOUND", "update id not found", 0, "not_applied");
            return -1;
        }
        if (json_get_str(args, "plan_digest", digest, sizeof(digest), 1, err) < 0) return -1;
        if (!mcp_update_used || strcmp(mcp_update_state, "VERIFIED") != 0) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "update is not verified", 0, "not_applied");
            return -1;
        }
        if (strcmp(digest, mcp_update_plan) != 0) {
            mcp_err_set(err, "CONFLICT", "plan digest mismatch", 0, "not_applied");
            return -1;
        }
        mcp_err_set(err, "UNSUPPORTED", "package install is not implemented", 0, "not_applied");
        return -1;
    }
    if (strcmp(name, "ml_update_abort") == 0) {
        char uid[MCP_ID_MAX];
        if (json_get_str(args, "update_id", uid, sizeof(uid), 1, err) < 0) return -1;
        if (!mcp_update_used || strcmp(uid, mcp_update_id) != 0) {
            mcp_err_set(err, "NOT_FOUND", "no staged update", 0, "not_applied");
            return -1;
        }
        if (mcp_update_used && strcmp(mcp_update_state, "COMMITTING") == 0) {
            mcp_err_set(err, "RECOVERY_REQUIRED", "commit passed the safe abort boundary", 0, "unknown");
            return -1;
        }
        {
            int hi;
            for (hi = 0; hi < MCP_HANDLES; hi++) {
                if (mcp_handles[hi].used && strcmp(mcp_handles[hi].mode, "update") == 0)
                    mcp_handle_release(&mcp_handles[hi]);
            }
        }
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
        if (json_get_bool(args, "dry_run", &dry, 0, 1, err) < 0) return -1;
        if (!dry) {
            mcp_err_set(err, "UNSUPPORTED", "update rollback is not implemented", 0, "not_applied");
            return -1;
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"dry_run\":true,\"applied\":false,\"reboot_required\":false,\"recovery\":\"restore backup with a card reader if USB rollback is unavailable\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_update_confirm_boot") == 0) {
        char expected[129];
        char uid[MCP_ID_MAX];
        char model[32], serial[32], fw[32], mlver[48], build[48], boot[32];
        if (json_get_str(args, "update_id", uid, sizeof(uid), 1, err) < 0) return -1;
        if (mcp_update_used && uid[0] && strcmp(uid, mcp_update_id) != 0) {
            mcp_err_set(err, "NOT_FOUND", "update id not found", 0, "not_applied");
            return -1;
        }
        if (json_get_str(args, "expected_build_id", expected, sizeof(expected), 1, err) < 0) return -1;
        plat_identity(model, sizeof(model), serial, sizeof(serial), fw, sizeof(fw),
                      mlver, sizeof(mlver), build, sizeof(build), boot, sizeof(boot));
        if (strcmp(expected, build) != 0) {
            mcp_err_set(err, "CONFLICT", "expected_build_id does not match running build", 0, "not_applied");
            return -1;
        }
        if (strcmp(mcp_update_state, "INSTALLED_PENDING_BOOT") != 0) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "no pending boot to confirm", 0, "not_applied");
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
