#include "mcp_priv.h"

/* Undo applied changes newest first, so a key changed twice in one batch
 * ends at its value from before the batch, not at the intermediate one. */
static int ml_rollback(char prev_key[][48], const int *prev_val, int prev_n)
{
    int i, ok = 1;
    for (i = prev_n - 1; i >= 0; i--) {
        int back = 0;
        if (plat_ml_setting_set(prev_key[i], prev_val[i]) < 0 ||
            plat_ml_setting_get(prev_key[i], &back) < 0 ||
            back != prev_val[i]) ok = 0;
    }
    return ok;
}

/* Entries with a select function that were approved before modules could mark them.
 * NULL entry = every entry of that submenu. */
static const char *const menu_allow[][2] = {
    {"Auto exposure", NULL},
    {"DotTune AFMA", "Scan type"},
    {"DotTune AFMA", "Scan passes"},
    {"RAW video", "Resolution"},
    {"RAW video", "1080p format"},
    {"RAW video", "Frame buffers"},
    {"RAW video", "Write while recording"},
    {"RAW video", "RAW card"},
    {"RAW video", "Frame rate"},
    {"RAW video", "4K on two cards"},
    {"RAW video", "HDR+ output"},
    {"Slate and markers", "Scene"},
    {"Slate and markers", "Shot"},
    {"Focus Peak", "Threshold"},
    {"HDR+ / Night Sight", "Shots"},
    {"HDR+ / Night Sight", "Method"},
    {"Config options", "Config AutoSave"},
    {"Config options", "Config preset"},
    {"Debug", "Show GUI events"},
};
/* Plain numbers that other ML code later turns into more than an ML setting; the menu data
 * cannot show that. New modules use SCRIPT_SET_NO instead.
 * NULL matches any menu or any entry. */
static const char *const menu_deny[][3] = {
    {NULL, "Preferred card", "changes a stored Canon setting"},
    {"Image file naming", NULL, "changes Canon's file numbers"},
    {NULL, "Force style for REC", "changes a stored Canon setting"},
    {NULL, "HDR video", "changes stored Canon settings"},
    {NULL, "TG MMIO reads", "reads camera hardware directly"},
    {"Ramping options", "Enabled", "changes Canon's exposure settings"},
    {NULL, "Custom file prefix", "changes Canon's file names"},
};

static const char *menu_denied(const mcp_menu_item *it)
{
    unsigned i;
    for (i = 0; i < sizeof(menu_deny) / sizeof(menu_deny[0]); i++)
        if ((!menu_deny[i][0] || strcmp(menu_deny[i][0], it->menu) == 0) &&
            (!menu_deny[i][1] || strcmp(menu_deny[i][1], it->name) == 0)) return menu_deny[i][2];
    return 0;
}

const char *mcp_menu_why(const mcp_menu_item *it, int same_name)
{
    const char *why;
    unsigned i;
    if (it->own) return "MCP's own settings change only on the camera";
    if (it->modules && it->mark != 1) return "modules have their own tools";
    if (same_name > 1) return "another entry has the same names";
    if (it->mark == 2) return "its module does not allow it";
    if ((why = menu_denied(it))) return why;
    if (it->starts) return "starts an action or opens a submenu";
    if (it->mark == 1) return 0;
    for (i = 0; i < sizeof(menu_allow) / sizeof(menu_allow[0]); i++)
        if (strcmp(menu_allow[i][0], it->menu) == 0 &&
            (!menu_allow[i][1] || strcmp(menu_allow[i][1], it->name) == 0)) return 0;
    if (it->hidden) return "hidden in the menu";
    if (it->handler) return "runs its own function, which its module has not marked as a plain setting";
    if (it->action || !it->number) return "shows information or opens a submenu";
    if (it->max <= it->min) return "has no range";
    return 0;
}

/* Number of entries with these exact names; *it is the last one. */
static int menu_find(const char *menu, const char *entry, mcp_menu_item *it)
{
    mcp_menu_item now;
    int n = 0;
    memset(&now, 0, sizeof(now));
    while (plat_ml_menu_next(&now))
        if (strcmp(now.menu, menu) == 0 && strcmp(now.name, entry) == 0) { *it = now; n++; }
    return n;
}

/* Why this value cannot be set now, or 0. */
static const char *menu_value_block(const mcp_menu_item *it, int want)
{
    int split = !strcmp(it->name, "4K on two cards") || !strcmp(it->name, "Two-card RAW");
    if (want && ((split && plat_ml_config("raw.video.enabled")) ||
                 (!strcmp(it->menu, "Movie") && !strcmp(it->name, "RAW video") && plat_ml_config("raw4k2c.enabled"))))
        return "turn off the other RAW recorder first";
    return 0;
}

/* Checked first: ML steps an entry with a function through its other values until one fits. */
static int menu_value_ok(const mcp_menu_item *it, int want)
{
    if (!strcmp(it->menu, "RAW video") && !strcmp(it->name, "1080p format") && want > 2 && want != 6) return 0;
    return !it->number || it->max <= it->min || (want >= it->min && want <= it->max);
}

#define MENU_CHOICES 32
static void menu_put(mcp_out *r, const mcp_menu_item *it, const char *text, const char *why)
{
    int i;
    mcp_puts(r, "{\"menu\":");
    mcp_put_json_str(r, it->menu);
    mcp_puts(r, ",\"entry\":");
    mcp_put_json_str(r, it->name);
    mcp_puts(r, ",\"value\":");
    if (it->number) mcp_put_i32(r, it->value); else mcp_puts(r, "null");
    mcp_puts(r, ",\"text\":");
    if (text) mcp_put_json_str(r, text); else mcp_puts(r, "null");
    if (it->number && it->max > it->min) {
        mcp_puts(r, ",\"min\":");
        mcp_put_i32(r, it->min);
        mcp_puts(r, ",\"max\":");
        mcp_put_i32(r, it->max);
        if (it->choices && (uint32_t)it->max - (uint32_t)it->min < MENU_CHOICES) {
            mcp_puts(r, ",\"choices\":[");
            for (i = 0; i <= it->max - it->min; i++) {
                if (i) mcp_putc(r, ',');
                mcp_put_json_str(r, it->choices[i] ? it->choices[i] : "");
            }
            mcp_putc(r, ']');
        }
    }
    mcp_puts(r, ",\"writable\":");
    mcp_puts(r, why ? "false" : "true");
    if (why) {
        mcp_puts(r, ",\"why\":");
        mcp_put_json_str(r, why);
    }
    mcp_putc(r, '}');
}

/* Ends a page early rather than overflow the reply, which carries every byte twice. */
#define MENU_PAGE (MCP_JSON_MAX / 3)
static int ml_menu_list(const jobject *args, mcp_out *r, mcp_err *err)
{
    char only[36], cursor[32], part[2048], text[36];
    mcp_menu_item it, same;
    uint32_t start = 0;
    int32_t limit = 16;
    int n = 0, sent = 0, used = 0, more = 0;
    if (json_get_str(args, "menu", only, sizeof(only), 0, err) < 0) return -1;
    if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
    if (json_get_i32(args, "limit", &limit, 0, err) < 0) return -1;
    if (limit < 1 || limit > 32) limit = 16;
    memset(&it, 0, sizeof(it));
    while (plat_ml_menu_next(&it)) if (!only[0] || strcmp(it.menu, only) == 0) n++;
    if (only[0] && !n) {
        mcp_err_set(err, "NOT_FOUND", "no such ML menu", 0, "not_applied");
        return -1;
    }
    if (mcp_cursor_u32(cursor, (uint32_t)n, &start, err) < 0) return -1;
    mcp_write_ok_prefix(r);
    mcp_puts(r, "{\"total\":");
    mcp_put_i32(r, n);
    mcp_puts(r, ",\"settings\":[");
    memset(&it, 0, sizeof(it));
    n = 0;
    while (plat_ml_menu_next(&it)) {
        mcp_out o;
        const char *why, *shown = 0;
        int count;
        if (only[0] && strcmp(it.menu, only)) continue;
        if (n++ < (int)start) continue;
        if (sent >= limit) { more = 1; break; }
        count = menu_find(it.menu, it.name, &same);
        why = mcp_menu_why(&it, count);
        /* Text functions of entries without a number, and of the refused ones here, may draw on the screen. */
        if (count == 1 && !it.modules && (!it.draws || (it.number && !menu_denied(&it))) &&
            plat_ml_menu_text(it.menu, it.name, text, sizeof(text)) == 0) {
            shown = text;
            menu_find(it.menu, it.name, &it);   /* the text function may have changed number and range */
        }
        mcp_out_init(&o, part, sizeof(part));
        menu_put(&o, &it, shown, why);
        if (o.err) {        /* choices too long for one entry */
            it.choices = 0;
            mcp_out_init(&o, part, sizeof(part));
            menu_put(&o, &it, shown, why);
        }
        if (sent && used + o.len > MENU_PAGE) { more = 1; break; }
        if (sent++) mcp_putc(r, ',');
        mcp_puts(r, part);
        used += o.len;
    }
    mcp_puts(r, "],\"next_cursor\":");
    if (more) {
        mcp_out o;
        mcp_out_init(&o, cursor, sizeof(cursor));
        mcp_put_u32(&o, start + (uint32_t)sent);
        mcp_put_json_str(r, cursor);
    } else mcp_puts(r, "null");
    mcp_putc(r, '}');
    mcp_write_ok_suffix(r);
    return 0;
}

static int ml_menu(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    char menu[36], entry[36], text[36];
    mcp_menu_item it;
    const char *refused;
    int rc, count;
    int32_t want = 0;
    int set = strcmp(name, "ml_menu_set") == 0;
    if (strcmp(name, "ml_menu_run") == 0) {
        const char *why;
        int act;
        if (json_get_str(args, "action", entry, sizeof(entry), 1, err) < 0) return -1;
        act = !strcmp(entry, "hfr_clip") ? ML_RUN_HFR : strcmp(entry, "creative_make") == 0 ? ML_RUN_MAKE : strcmp(entry, "creative_stop") == 0 ? ML_RUN_STOP :
              strcmp(entry, "hdr_merge") == 0 ? ML_RUN_HDR : strcmp(entry, "hdr_cancel") == 0 ? ML_RUN_HDR_CANCEL : ML_RUN_PRECAPTURE;
        if (act == ML_RUN_PRECAPTURE && strcmp(entry, "precapture_save")) {
            mcp_err_set(err, "INVALID_ARGUMENT", "unknown action", 0, "not_applied");
            return -1;
        }
        why = plat_ml_menu_run(act);
        if (why) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", why, 0, "not_applied");
            return -1;
        }
        mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"requested\":");
        mcp_put_json_str(r, entry);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_menu_list") == 0) return ml_menu_list(args, r, err);
    if (json_get_str(args, "menu", menu, sizeof(menu), 1, err) < 0) return -1;
    if (json_get_str(args, "entry", entry, sizeof(entry), 1, err) < 0) return -1;
    if (set && json_get_i32(args, "value", &want, 1, err) < 0) return -1;
    count = menu_find(menu, entry, &it);
    if (!count) {
        mcp_err_set(err, "NOT_FOUND", "no such ML menu entry", 0, "not_applied");
        return -1;
    }
    refused = mcp_menu_why(&it, count);
    if (set) {
        if (refused) {
            mcp_err_set(err, "UNSUPPORTED", refused, 0, "not_applied");
            return -1;
        }
        if (plat_ml_menu_recording()) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "a clip is recording or saving; stop it first", 1, "not_applied");
            return -1;
        }
        if ((refused = menu_value_block(&it, want))) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", refused, 0, "not_applied");
            return -1;
        }
        /* RAW video / Resolution picks its number and range for the movie mode in its text function. */
        if (plat_ml_menu_text(menu, entry, text, sizeof(text)) < 0 || !menu_find(menu, entry, &it) || !menu_value_ok(&it, want)) {
            mcp_err_set(err, "INVALID_ARGUMENT", "value is outside the range of this menu entry", 0, "not_applied");
            return -1;
        }
        rc = plat_ml_menu_write(menu, entry, want);
        if (!menu_find(menu, entry, &it) || !rc || (!it.handler && it.number && it.value != want)) {
            mcp_err_set(err, "INVALID_ARGUMENT", "the menu did not accept this value; read it back", 0, "unknown");
            return -1;
        }
        mcp_bump_revision();
    }
    /* Asked for by name, so its text function runs even if it may draw; never with a double name. */
    rc = count == 1 ? plat_ml_menu_text(menu, entry, text, sizeof(text)) : -1;
    if (rc == 0) menu_find(menu, entry, &it);
    mcp_write_ok_prefix(r);
    menu_put(r, &it, rc < 0 ? 0 : text, refused);
    mcp_write_ok_suffix(r);
    return 0;
}

int mcp_svc_ml_config(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strncmp(name, "ml_menu_", 8) == 0) return ml_menu(name, args, r, err);
    if (strcmp(name, "ml_settings_list") == 0) {
        int i, n = plat_ml_setting_count();
        int start = 0, emitted = 0, limit = 32, last = -1;
        int32_t want = 32;
        char cursor[32], scope[16], module_id[16];
        if (json_get_str(args, "cursor", cursor, sizeof(cursor), 0, err) < 0) return -1;
        if (json_get_str(args, "scope", scope, sizeof(scope), 0, err) < 0) return -1;
        if (json_get_str(args, "module_id", module_id, sizeof(module_id), 0, err) < 0) return -1;
        if (json_get_i32(args, "limit", &want, 0, err) < 0) return -1;
        {
            uint32_t start_u = 0;
            if (mcp_cursor_u32(cursor, (uint32_t)n, &start_u, err) < 0) return -1;
            start = (int)start_u;
        }
        if (want > 0 && want <= 32) limit = want;
        if (module_id[0]) {
            int mi, found = 0, mn = plat_module_count();
            for (mi = 0; mi < mn; mi++) {
                char nm[16];
                int en = 0, loaded = 0;
                plat_module_desc(mi, nm, sizeof(nm), &en, &loaded);
                if (strcmp(nm, module_id) == 0) { found = 1; break; }
            }
            if (!found) {
                mcp_err_set(err, "NOT_FOUND", "module_id not found", 0, "not_applied");
                return -1;
            }
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"settings\":[");
        for (i = start; i < n && emitted < limit; i++) {
            char key[48];
            int value = 0, defv = 0, is_mod;
            plat_ml_setting_desc(i, key, sizeof(key), &value, &defv);
            is_mod = strncmp(key, "module.", 7) == 0;
            if (scope[0] && strcmp(scope, "all") != 0) {
                if (strcmp(scope, "module") == 0 && !is_mod) continue;
                if (strcmp(scope, "core") == 0 && is_mod) continue;
            }
            if (module_id[0]) {
                /* This build has no per-module setting namespace. */
                continue;
            }
            if (emitted) mcp_putc(r, ',');
            mcp_puts(r, "{\"key\":");
            mcp_put_json_str(r, key);
            mcp_puts(r, ",\"value\":");
            mcp_put_i32(r, value);
            mcp_puts(r, ",\"default\":");
            mcp_put_i32(r, defv);
            mcp_puts(r, ",\"persist\":false}");
            emitted++;
            last = i;
        }
        mcp_puts(r, "],\"next_cursor\":");
        if (last >= 0 && last + 1 < n) {
            char cbuf[16];
            mcp_out co;
            mcp_out_init(&co, cbuf, sizeof(cbuf));
            mcp_put_i32(&co, last + 1);
            mcp_put_json_str(r, cbuf);
        } else mcp_puts(r, "null");
        if (module_id[0]) {
            mcp_puts(r, ",\"reason\":\"ML settings on this build are not namespaced by module_id\"");
        }
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_get") == 0) {
        const jfield *keys = json_get(args, "keys");
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"values\":[");
        if (keys && keys->type == JV_ARR) {
            const char *p = keys->raw;
            int n = keys->rawlen, i = 0, first = 1;
            while (i < n) {
                if (p[i] == '"') {
                    char key[48];
                    int k = 0, value = 0;
                    i++;
                    while (i < n && p[i] != '"' && k + 1 < (int)sizeof(key)) key[k++] = p[i++];
                    if (i < n && p[i] != '"') {
                        mcp_err_set(err, "INVALID_ARGUMENT", "setting key does not fit", 0, "not_applied");
                        return -1;
                    }
                    if (k == 0) {
                        mcp_err_set(err, "INVALID_ARGUMENT", "setting key is empty", 0, "not_applied");
                        return -1;
                    }
                    key[k] = 0;
                    if (i < n && p[i] == '"') i++;
                    if (!first) mcp_putc(r, ',');
                    first = 0;
                    mcp_puts(r, "{\"key\":");
                    mcp_put_json_str(r, key);
                    if (plat_ml_setting_get(key, &value) < 0) mcp_puts(r, ",\"value\":null}");
                    else {
                        mcp_puts(r, ",\"value\":");
                        mcp_put_i32(r, value);
                        mcp_putc(r, '}');
                    }
                    continue;
                }
                i++;
            }
        }
        mcp_puts(r, "]}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_set") == 0) {
        char key[48];
        int32_t value = 0;
        int persist = 0, actual = 0;
        if (json_get_str(args, "key", key, sizeof(key), 1, err) < 0) return -1;
        if (json_get_i32(args, "value", &value, 1, err) < 0) return -1;
        if (json_get_bool(args, "persist", &persist, 0, 0, err) < 0) return -1;
        if (plat_ml_setting_set(key, value) < 0) {
            mcp_err_set(err, "UNSUPPORTED", "unknown or unsettable ML setting", 0, "not_applied");
            return -1;
        }
        plat_ml_setting_get(key, &actual);
        if (actual != value) {
            mcp_err_set(err, "OUTCOME_UNKNOWN", "ML setting readback does not match the requested value", 0, "unknown");
            return -1;
        }
        if (persist && plat_ml_setting_save() < 0) {
            mcp_err_set(err, "IO_ERROR", "config save failed", 0, "unknown");
            return -1;
        }
        mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"key\":");
        mcp_put_json_str(r, key);
        mcp_puts(r, ",\"value\":");
        mcp_put_i32(r, actual);
        mcp_puts(r, ",\"dirty\":");
        mcp_puts(r, persist ? "false" : "true");
        mcp_puts(r, strcmp(key, "module.autoload") == 0 ? ",\"restart_required\":true}" : ",\"restart_required\":false}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_set_many") == 0) {
        int dry = 0, persist = 0;
        const jfield *changes = json_get(args, "changes");
        /* 16 applied entries of a known key ({"key":<24>,"status":"applied","value":<11>})
         * plus the trailer. */
        char report[1280];
        mcp_out rep;
        int failed = 0, rolled = 0, rollback_ok = 1, stop = 0, first = 1, applied = 0;
        char failed_key[48];
        char prev_key[16][48];
        int prev_val[16];
        int prev_n = 0;
        failed_key[0] = 0;
        if (json_get_bool(args, "dry_run", &dry, 0, 0, err) < 0) return -1;
        if (json_get_bool(args, "persist", &persist, 0, 0, err) < 0) return -1;
        mcp_out_init(&rep, report, (int)sizeof(report));
        mcp_puts(&rep, "{\"outcomes\":[");
        if (changes && changes->type == JV_ARR) {
            const char *p = changes->raw;
            int n = changes->rawlen, i = 0;
            while (i < n) {
                if (p[i] == '{') {
                    char key[48] = {0};
                    int value = 0, actual = 0, previous = 0, j = i, depth = 0, start = i, in_str = 0, fi;
                    int saw_value = 0;
                    jobject change;
                    mcp_err perr;
                    for (; j < n; j++) {
                        char c = p[j];
                        if (in_str) {
                            if (c == '\\' && j + 1 < n) { j++; continue; }
                            if (c == '"') in_str = 0;
                            continue;
                        }
                        if (c == '"') { in_str = 1; continue; }
                        if (c == '{') depth++;
                        else if (c == '}') {
                            depth--;
                            if (depth == 0) { j++; break; }
                        }
                    }
                    if (depth != 0) {
                        ml_rollback(prev_key, prev_val, prev_n);
                        mcp_err_set(err, "INVALID_ARGUMENT", "batch change object is truncated", 0, "not_applied");
                        return -1;
                    }
                    memset(&perr, 0, sizeof(perr));
                    if (json_parse_object(p + start, j - start, &change, &perr) < 0) {
                        ml_rollback(prev_key, prev_val, prev_n);
                        mcp_err_set(err, "INVALID_ARGUMENT", "batch change is not a valid object", 0, "not_applied");
                        return -1;
                    }
                    for (fi = 0; fi < change.n; fi++) {
                        if (strcmp(change.f[fi].key, "key") != 0 && strcmp(change.f[fi].key, "value") != 0) {
                            ml_rollback(prev_key, prev_val, prev_n);
                            mcp_err_set(err, "INVALID_ARGUMENT", "unknown batch change field", 0, "not_applied");
                            return -1;
                        }
                    }
                    {
                        const jfield *kf = json_get(&change, "key");
                        if (!kf || kf->type != JV_STR) {
                            ml_rollback(prev_key, prev_val, prev_n);
                            mcp_err_set(err, "INVALID_ARGUMENT", "batch key is required", 0, "not_applied");
                            return -1;
                        }
                        if (kf->slen >= (int)sizeof(key)) {
                            ml_rollback(prev_key, prev_val, prev_n);
                            mcp_err_set(err, "INVALID_ARGUMENT", "setting key does not fit", 0, "not_applied");
                            return -1;
                        }
                    }
                    if (json_get_str(&change, "key", key, sizeof(key), 1, err) < 0) {
                        ml_rollback(prev_key, prev_val, prev_n);
                        return -1;
                    }
                    {
                        const jfield *vf = json_get(&change, "value");
                        int32_t parsed = 0;
                        if (!vf) {
                            ml_rollback(prev_key, prev_val, prev_n);
                            mcp_err_set(err, "INVALID_ARGUMENT", "batch value is required", 0, "not_applied");
                            return -1;
                        }
                        if (vf->type == JV_INT) {
                            if (vf->i < -2147483648LL || vf->i > 2147483647LL) {
                                ml_rollback(prev_key, prev_val, prev_n);
                                mcp_err_set(err, "OUT_OF_RANGE", "setting value does not fit in 32 bits", 0, "not_applied");
                                return -1;
                            }
                            value = (int)vf->i;
                            saw_value = 1;
                        } else if (vf->type == JV_STR && vf->s &&
                                   mcp_parse_i32(vf->s, &parsed) == 0) {
                            value = parsed;
                            saw_value = 1;
                        }
                    }
                    if (!saw_value || !key[0]) {
                        ml_rollback(prev_key, prev_val, prev_n);
                        mcp_err_set(err, "INVALID_ARGUMENT", "batch value must be an integer", 0, "not_applied");
                        return -1;
                    }
                    if (!first) mcp_putc(&rep, ',');
                    first = 0;
                    mcp_puts(&rep, "{\"key\":");
                    mcp_put_json_str(&rep, key);
                    if (dry || stop) {
                        mcp_puts(&rep, stop ? ",\"status\":\"skipped\"}" : ",\"status\":\"planned\"}");
                    } else if (plat_ml_setting_get(key, &previous) < 0) {
                        failed = 1;
                        strncpy(failed_key, key, sizeof(failed_key) - 1);
                        mcp_puts(&rep, ",\"status\":\"failed\"}");
                        if (prev_n) {
                            rolled = 1;
                            if (!ml_rollback(prev_key, prev_val, prev_n)) rollback_ok = 0;
                        }
                        stop = 1;
                    } else {
                        if (prev_n < 16) {
                            strncpy(prev_key[prev_n], key, sizeof(prev_key[0]) - 1);
                            prev_key[prev_n][sizeof(prev_key[0]) - 1] = 0;
                            prev_val[prev_n] = previous;
                            prev_n++;
                        } else rollback_ok = 0;
                        if (plat_ml_setting_set(key, value) < 0 ||
                            plat_ml_setting_get(key, &actual) < 0 || actual != value) {
                            failed = 1;
                            strncpy(failed_key, key, sizeof(failed_key) - 1);
                            mcp_puts(&rep, ",\"status\":\"failed\"}");
                            rolled = 1;
                            if (!ml_rollback(prev_key, prev_val, prev_n)) rollback_ok = 0;
                            stop = 1;
                        } else {
                            applied++;
                            mcp_puts(&rep, ",\"status\":\"applied\",\"value\":");
                            mcp_put_i32(&rep, actual);
                            mcp_putc(&rep, '}');
                        }
                    }
                    i = j;
                    continue;
                }
                i++;
            }
        }
        mcp_puts(&rep, "],\"partial\":");
        mcp_puts(&rep, failed ? "true" : "false");
        mcp_puts(&rep, ",\"rolled_back\":");
        mcp_puts(&rep, rolled && rollback_ok ? "true" : "false");
        mcp_putc(&rep, '}');
        if (rep.err) {
            /* Changes are already applied here: drop the per-key list rather
             * than turn a completed batch into an error. */
            mcp_out_init(&rep, report, (int)sizeof(report));
            mcp_puts(&rep, "{\"outcomes\":null,\"outcomes_truncated\":true,\"partial\":");
            mcp_puts(&rep, failed ? "true" : "false");
            mcp_puts(&rep, ",\"rolled_back\":");
            mcp_puts(&rep, rolled && rollback_ok ? "true" : "false");
            mcp_putc(&rep, '}');
        }
        if (!dry && failed) {
            mcp_err_set(err, applied ? "PARTIAL" : "UNSUPPORTED",
                        failed_key[0] ? "ML batch change failed" : "one or more ML setting changes failed",
                        0, rolled && rollback_ok ? "not_applied" : "unknown");
            {
                mcp_out d;
                int pass;
                /* A full report can exceed the details buffer; keep the failed key. */
                for (pass = 0; pass < 2; pass++) {
                    mcp_out_init(&d, err->details, (int)sizeof(err->details));
                    mcp_puts(&d, "{\"failed_key\":");
                    mcp_put_json_str(&d, failed_key);
                    mcp_puts(&d, ",\"rolled_back\":");
                    mcp_puts(&d, rolled && rollback_ok ? "true" : "false");
                    if (pass) mcp_puts(&d, ",\"report\":null,\"report_truncated\":true");
                    else {
                        mcp_puts(&d, ",\"report\":");
                        mcp_puts(&d, report);
                    }
                    mcp_putc(&d, '}');
                    if (!d.err) break;
                }
                if (d.err) err->details[0] = 0;
            }
            return -1;
        }
        if (!dry && persist && plat_ml_setting_save() < 0) {
            mcp_err_set(err, "IO_ERROR", "config save failed after the batch was applied", 0, "unknown");
            return -1;
        }
        if (!dry) mcp_bump_revision();
        mcp_write_ok_prefix(r);
        mcp_puts(r, report);
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_reset") == 0) {
        mcp_err_set(err, "UNSUPPORTED", "ML setting reset is limited to known defaults after validation", 0, "not_applied");
        return -1;
    }
    if (strcmp(name, "ml_settings_save") == 0) {
        char job[MCP_ID_MAX];
        if (plat_is_recording() || mcp_capture_busy) {
            mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "config save refused while recording or capture is active", 0, "not_applied");
            return -1;
        }
        if (plat_ml_setting_save() < 0) {
            mcp_err_set(err, "IO_ERROR", "config save failed", 0, "unknown");
            return -1;
        }
        if (mcp_job_create("succeeded", "saved", job) < 0) job[0] = 0;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"job_id\":");
        mcp_put_job_id(r, job);
        mcp_puts(r, ",\"state\":\"succeeded\",\"durable\":false,\"reason\":\"save return is not a media durability proof\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_load") == 0) {
        mcp_err_set(err, "UNSUPPORTED", "safe live reload of ML configuration is not proven", 0, "not_applied");
        return -1;
    }
    if (strcmp(name, "ml_settings_export") == 0) {
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"schema\":1,\"build\":");
        mcp_put_json_str(r, mcp_boot_id);
        mcp_puts(r, ",\"settings\":[");
        {
            int i, n = plat_ml_setting_count();
            for (i = 0; i < n && i < 32; i++) {
                char key[48];
                int value = 0, defv = 0;
                plat_ml_setting_desc(i, key, sizeof(key), &value, &defv);
                if (i) mcp_putc(r, ',');
                mcp_puts(r, "{\"key\":");
                mcp_put_json_str(r, key);
                mcp_puts(r, ",\"value\":");
                mcp_put_i32(r, value);
                mcp_putc(r, '}');
            }
        }
        mcp_puts(r, "]}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ml_settings_import") == 0) {
        int dry = 1;
        if (json_get_bool(args, "dry_run", &dry, 0, 1, err) < 0) return -1;
        if (!plat_is_fake()) {
            mcp_err_set(err, "UNSUPPORTED", "ML settings import requires host artifact validation", 0, "not_applied");
            return -1;
        }
        if (!dry) {
            mcp_err_set(err, "UNSUPPORTED", "ML settings import apply is not validated", 0, "not_applied");
            return -1;
        }
        {
            char artifact[65];
            if (json_get_str(args, "artifact_id", artifact, sizeof(artifact), 1, err) < 0) return -1;
            if (!artifact[0]) {
                mcp_err_set(err, "NOT_FOUND", "import artifact is required", 0, "not_applied");
                return -1;
            }
        }
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"dry_run\":true,\"plan\":[],\"applied\":false,\"reason\":\"import artifact is host-owned; camera plan is empty until apply is validated\"}");
        mcp_write_ok_suffix(r);
        return 0;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown ML settings tool", 0, "not_applied");
    return -1;
}
