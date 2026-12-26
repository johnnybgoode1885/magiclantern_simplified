#include "mcp_priv.h"

/* The camera's screen, buttons and touch, so that Canon's and ML's own menu code changes a setting. */

static uint32_t ui_shot_id;
static int ui_shot_words = 20000;       /* size of the last picture */

static const struct { const char *name; int press, release; } keys[] = {
    {"menu", 0x06, -1}, {"set", 0x04, 0x05}, {"info", 0x07, -1}, {"play", 0x0B, -1}, {"q", 0x1D, -1},
    {"trash", 0x0D, -1}, {"rate", 0x21, -1},
    {"up", 0x2F, 0x2E}, {"down", 0x36, 0x2E}, {"left", 0x33, 0x2E}, {"right", 0x32, 0x2E},
    {"wheel_up", 0x00, -1}, {"wheel_down", 0x01, -1}, {"dial_left", 0x02, -1}, {"dial_right", 0x03, -1},
    {"zoom", 0x12, 0x13},
};

static void put_state(mcp_out *r, const char *menu)
{
    const char *in, *name;
    struct mcp_ui_state s = {0, 0, 0, 0, 0};
    const char *no = plat_ui_refused();
    plat_ui_state(&s);
    mcp_puts(r, "\"menu\":");
    mcp_put_json_str(r, !s.menu ? "none" : s.ml ? "ml" : "canon");
    mcp_puts(r, ",\"tab\":");
    mcp_put_i32(r, s.tab);
    mcp_puts(r, ",\"gui_mode\":");
    mcp_put_i32(r, s.gui_mode);
    mcp_puts(r, ",\"display\":");
    mcp_puts(r, s.display ? "true" : "false");
    mcp_puts(r, ",\"refused\":");
    if (no) mcp_put_json_str(r, no);
    else mcp_puts(r, "null");
    mcp_puts(r, ",\"row\":");
    if (plat_ml_menu_row(menu, &in, &name)) {
        mcp_puts(r, "{\"menu\":");
        mcp_put_json_str(r, in);
        mcp_puts(r, ",\"entry\":");
        mcp_put_json_str(r, name);
        mcp_putc(r, '}');
    } else mcp_puts(r, "null");
}

static int refused(int rc, mcp_err *err)
{
    const char *no = plat_ui_refused();
    if (rc == 0 && !no) return 0;
    mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", no ? no : "the camera did not take the button", 1, "not_applied");
    return -1;
}

void mcp_ui_drop_shot(void)
{
    mcp_handle *h = ui_shot_id ? mcp_handle_find_id(ui_shot_id) : 0;
    if (h && h->kind == 4) mcp_handle_drop(h);
    ui_shot_id = 0;
}

int mcp_svc_ui(const char *name, const jobject *args, mcp_out *r, mcp_err *err)
{
    if (strcmp(name, "ui_state") == 0) {
        char menu[64];
        menu[0] = 0;
        if (json_get_str(args, "menu", menu, sizeof(menu), 0, err) < 0) return -1;
        mcp_write_ok_prefix(r);
        mcp_putc(r, '{');
        put_state(r, menu[0] ? menu : 0);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ui_key") == 0) {
        char key[16];
        int32_t count = 1;
        unsigned k;
        if (json_get_str(args, "key", key, sizeof(key), 1, err) < 0) return -1;
        if (json_get_i32(args, "count", &count, 0, err) < 0) return -1;
        for (k = 0; k < sizeof(keys) / sizeof(keys[0]) && strcmp(key, keys[k].name) != 0; k++) {}
        if (k == sizeof(keys) / sizeof(keys[0])) {
            mcp_err_set(err, "INVALID_ARGUMENT", "unknown button", 0, "not_applied");
            return -1;
        }
        if (count < 1 || count > 20) {
            mcp_err_set(err, "OUT_OF_RANGE", "count must be 1 to 20", 0, "not_applied");
            return -1;
        }
        if (refused(0, err) < 0) return -1;
        while (count-- > 0)
            if (refused(plat_ui_button(keys[k].press, keys[k].release), err) < 0) return -1;
        mcp_write_ok_prefix(r);
        mcp_putc(r, '{');
        put_state(r, 0);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ui_tap") == 0) {
        int32_t x = 0, y = 0;
        if (json_get_i32(args, "x", &x, 1, err) < 0 || json_get_i32(args, "y", &y, 1, err) < 0) return -1;
        if (x < 0 || x >= MCP_UI_W || y < 0 || y >= MCP_UI_H) {
            mcp_err_set(err, "OUT_OF_RANGE", "the screen is 720 x 480", 0, "not_applied");
            return -1;
        }
        if (refused(0, err) < 0 || refused(plat_ui_tap(x, y), err) < 0) return -1;
        mcp_write_ok_prefix(r);
        mcp_putc(r, '{');
        put_state(r, 0);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    if (strcmp(name, "ui_screen") == 0) {
        char have[12], hex[12];
        uint32_t hash = 0;
        int words, got, i;
        mcp_handle *h;
        have[0] = 0;
        if (json_get_str(args, "have", have, sizeof(have), 0, err) < 0) return -1;
        /* One pass is enough while the picture is about as complex as the last one. */
        mcp_ui_drop_shot();
        h = 0;
        for (words = ui_shot_words + ui_shot_words / 4 + 4096;; words = got + got / 4 + 1024) {
            if (words > MCP_UI_W * MCP_UI_H) words = MCP_UI_W * MCP_UI_H;
            h = mcp_handle_alloc(4);
            if (!h) {
                mcp_err_set(err, "QUOTA_EXCEEDED", "no free handles", 1, "not_applied");
                return -1;
            }
            if (mcp_handle_ensure_blob(h, (uint32_t)words * 4) < 0) {
                mcp_handle_release(h);
                mcp_err_set(err, "QUOTA_EXCEEDED", "no memory for the screen picture", 1, "not_applied");
                return -1;
            }
            got = plat_ui_screen((uint32_t *)mcp_handle_bytes(h), words, &hash);
            if (got > 0 && got <= words) break;
            mcp_handle_release(h);
            if (got <= 0) {
                mcp_err_set(err, "NOT_AVAILABLE_IN_STATE", "the camera's screen cannot be read now", 1, "not_applied");
                return -1;
            }
        }
        ui_shot_words = got;
        for (i = 0; i < 8; i++) hex[i] = "0123456789abcdef"[hash >> (28 - 4 * i) & 15];
        hex[8] = 0;
        if (strcmp(have, hex) == 0) {
            mcp_handle_release(h);
            mcp_write_ok_prefix(r);
            mcp_puts(r, "{\"unchanged\":true,\"hash\":");
            mcp_put_json_str(r, hex);
            mcp_putc(r, ',');
            put_state(r, 0);
            mcp_putc(r, '}');
            mcp_write_ok_suffix(r);
            return 0;
        }
        h->size = h->received = (uint32_t)got * 4;
        ui_shot_id = h->id;
        mcp_write_ok_prefix(r);
        mcp_puts(r, "{\"unchanged\":false,\"hash\":");
        mcp_put_json_str(r, hex);
        mcp_puts(r, ",\"width\":720,\"height\":480,\"format\":\"bgr-run\",\"size\":");
        mcp_put_u32(r, h->size);
        mcp_puts(r, ",\"object_id\":");
        {
            char id[MCP_ID_MAX];
            mcp_id_from_u32(id, "art-", h->id, h->generation);
            mcp_put_json_str(r, id);
        }
        mcp_puts(r, ",\"bulk_handle\":");
        mcp_put_u32(r, h->id);
        mcp_putc(r, ',');
        put_state(r, 0);
        mcp_putc(r, '}');
        mcp_write_ok_suffix(r);
        return 0;
    }
    mcp_err_set(err, "UNSUPPORTED", "unknown screen tool", 0, "not_applied");
    return -1;
}
