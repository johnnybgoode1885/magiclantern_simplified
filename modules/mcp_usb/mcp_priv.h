#ifndef MCP_PRIV_H
#define MCP_PRIV_H

#include "mcp.h"
#include "schema_gen.h"

#ifdef MCP_HOST
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#else
#include <string.h>
#endif

enum {
    JV_NULL = 0,
    JV_BOOL,
    JV_INT,
    JV_STR,
    JV_OBJ,
    JV_ARR,
    JV_NUM
};

typedef struct {
    char key[32];
    int type;
    int b;
    int64_t i;
    char *s;
    int slen;
    const char *raw;
    int rawlen;
} jfield;

typedef struct {
    jfield f[24];
    int n;
    char pool[3072];
    int used;
    int tokens;
} jobject;

typedef struct {
    char *buf;
    int cap;
    int len;
    int err;
} mcp_out;

typedef struct {
    char code[32];
    char message[160];
    int retryable;
    char outcome[24];
    char details[1024];
} mcp_err;

typedef struct {
    int used;
    uint32_t id;
    uint32_t generation;
    uint32_t size;
    uint32_t align;
    char label[24];
    uint8_t *data;
    uint8_t *raw;
    int handles;
} mcp_ram;

typedef struct {
    int used;
    uint32_t id;
    uint32_t generation;
    int kind; /* 1 file read, 2 upload, 3 ram upload, 4 artifact */
    char volume[4];
    char path[160];
    char stage_path[160];
    char expected_etag[129];
    uint32_t mtime;
    int etag_checked;
    uint32_t range_off[16];
    uint32_t range_len[16];
    int range_n;
    uint32_t size;
    uint32_t received;
    uint32_t offset;
    uint32_t ram_id;
    uint32_t ram_gen;
    char mode[12];
    char sha256[65];
    uint8_t *blob;       /* memory-backed uploads and preview frames */
    uint32_t blob_cap;
    uint32_t read_ms;
    int read_active;
    uint32_t etag_seq;
} mcp_handle;

uint8_t *mcp_handle_bytes(mcp_handle *h);
uint32_t mcp_handle_cap(const mcp_handle *h);
int mcp_handle_ensure_blob(mcp_handle *h, uint32_t need);

typedef struct {
    int used;
    char id[MCP_ID_MAX];
    char state[20];
    int progress;
    char result[256];
    int result_truncated;
    int created_ms;
    int cancel;
} mcp_job;

/* SUBMIT data lands in payload straight from USB: keep it on whole cache lines. */
typedef struct {
    char payload[(MCP_JSON_MAX + 1 + 31) & ~31];
    int used;
    uint32_t request_id;
    int state;
    int acked;
    int cancelled;
    int payload_len;
    char method[32];
    int is_notification;
} __attribute__((aligned(32))) mcp_slot;

typedef struct {
    int kind;
    int ms;
    uint32_t seq;
    char text[80];
} mcp_event;

typedef struct {
    char op_id[48];
    const char *tool;   /* registry name; NULL while the mutation runs */
    uint8_t digest[32];
    char *result;       /* tool body; the reply envelope is rebuilt on replay */
    uint8_t used;
    uint8_t is_error;
    uint32_t seq;
} mcp_nonce;

void mcp_out_init(mcp_out *o, char *buf, int cap);
void mcp_putc(mcp_out *o, char c);
void mcp_puts(mcp_out *o, const char *s);
void mcp_putn(mcp_out *o, const char *s, int n);
int mcp_put_list_item(mcp_out *o, int index, const char *s, int reserve);
void mcp_put_u32(mcp_out *o, uint32_t v);
void mcp_put_i32(mcp_out *o, int32_t v);
void mcp_put_u64s(mcp_out *o, uint64_t v);
void mcp_put_json_str(mcp_out *o, const char *s);
void mcp_put_job_id(mcp_out *o, const char *job);
void mcp_put_hex(mcp_out *o, const uint8_t *p, int n);

int json_parse_object(const char *s, int n, jobject *o, mcp_err *err);
const jfield *json_get(const jobject *o, const char *key);
int json_get_str(const jobject *o, const char *key, char *dst, int cap, int required, mcp_err *err);
int json_get_i32(const jobject *o, const char *key, int32_t *dst, int required, mcp_err *err);
int json_get_u32(const jobject *o, const char *key, uint32_t *dst, int required, mcp_err *err);
int json_get_bool(const jobject *o, const char *key, int *dst, int required, int defv, mcp_err *err);
int json_reject_unknown(const jobject *o, const char **allowed, int nallowed, mcp_err *err);
int json_utf8_ok(const char *s, int n);

typedef struct {
    uint32_t h[8];
    uint8_t block[64];
    uint32_t used;
    uint64_t total;
} sha256_ctx;
void sha256_init(sha256_ctx *c);
void sha256_update(sha256_ctx *c, const uint8_t *data, uint32_t len);
void sha256_final(sha256_ctx *c, uint8_t out[32]);
void sha256(const uint8_t *data, uint32_t len, uint8_t out[32]);
int hmac_sha256(const uint8_t *key, uint32_t key_len, const uint8_t *data, uint32_t len, uint8_t out[32]);
void nonce_reset(void);
int nonce_reserve(const char *op_id, mcp_err *err);
void nonce_commit(const char *op_id, const char *tool, const char *digest, const char *result, int is_error);
extern volatile int mcp_core_lock;
extern volatile int mcp_unloading;
extern uint32_t mcp_last_req;
extern int mcp_menu_profile;
extern int mcp_priv_confirm;
extern int mcp_confirm_each;
extern int mcp_recording_owned;
extern int mcp_video_start_pending;
void mcp_reconcile_video_start(void);
int mcp_video_needs_finalize(void);
extern int mcp_video_stop_unknown;
/* video_stop answers so far that could not name the clip. */
extern int mcp_video_stop_misses;
/* MOVIE_REC_* asked for by the last video_start. */
extern int mcp_video_want;
extern char mcp_video_pending_clip[80];
extern int mcp_watch_until_ms;
char plat_drive_letter(const char *volume);
void mcp_fs_recover(void);
void mcp_fs_sweep_staging(void);
void mcp_update_boot(void);
void mcp_update_load(void);
void mcp_etag_of_path(const char *native, char *out, int cap);
const char *mcp_common_unavailable(const char *tool);
void mcp_clear_capture_state(void);
void mcp_liveview_reset_owned(void);
void mcp_liveview_drop_frames(void);
#ifdef MCP_HOST
extern int mcp_host_failpoint;
extern int mcp_host_fail_skip;
/* Host only: plat_delay_ms sleeps this many ms short, like a coarse RTOS tick. */
extern int mcp_host_delay_short;
/* Host only: the shutter counter does not track each shot. */
extern int mcp_host_no_shutter_count;
extern int mcp_host_corrupt_publish;
/* Host only: run bulk file I/O through the camera's queued worker path. */
extern int mcp_host_defer_bulk;
void plat_host_publish_clip(const char *logical);
void plat_test_set_free(uint64_t bytes);
/* mode 0 normal, 1 busy, 2 invalid, 3 unsupported model. */
void plat_test_set_shoot_pool(int mode, uint32_t bytes, int quality);
#endif
extern int mcp_expired_lock;
/* Lease idle-expired while an MCP recording (or pending clip) still needs video_stop. */
extern int mcp_lease_finalize_only;
void mcp_apply_deferred_expired_lock(void);
extern uint32_t mcp_event_seq;
extern int mcp_capture_busy;
extern uint32_t mcp_video_max_s;
extern int mcp_video_start_ms;
void sha256_hex(const uint8_t *data, uint32_t len, char out[65]);
int ct_equal(const uint8_t *a, const uint8_t *b, int n);

void mcp_err_set(mcp_err *e, const char *code, const char *msg, int retryable, const char *outcome);
void mcp_write_error(mcp_out *o, const mcp_err *e);
void mcp_write_ok_prefix(mcp_out *o);
void mcp_write_ok_suffix(mcp_out *o);

int mcp_path_normalize(const char *volume, const char *path, char *out, int cap, mcp_err *err);
int mcp_path_protected(const char *path);
int mcp_path_to_native(const char *volume, const char *logical, char *out, int cap, mcp_err *err);

void mcp_event_push(int kind, const char *text);
int mcp_event_first(uint32_t after_seq, int *gap);
int mcp_job_create(const char *state, const char *result, char *id_out);
mcp_job *mcp_job_find(const char *id);
mcp_handle *mcp_handle_alloc(int kind);
mcp_handle *mcp_handle_find_id(uint32_t id);
mcp_handle *mcp_handle_find_str(const char *id);
void mcp_handle_release(mcp_handle *h);
void mcp_handle_drop(mcp_handle *h);
void mcp_stage_gc(void);
int mcp_bulk_pending_read(uint32_t id);
void mcp_bulk_service(void);
int mcp_worker_delay_ms(void);
void mcp_bulk_reset(void);
int mcp_bulk_ensure(void);
void mcp_bulk_trim(int force);
uint8_t *mcp_bulk_rx(uint32_t len, uint32_t *rc);
void mcp_id_from_u32(char *dst, const char *prefix, uint32_t id, uint32_t gen);
int mcp_id_parse(const char *s, const char *prefix, uint32_t *id, uint32_t *gen);
int mcp_cursor_u32(const char *cursor, uint32_t max_ok, uint32_t *out, mcp_err *err);
int mcp_parse_i32(const char *s, int32_t *out);

int mcp_policy_check(const struct mcp_tool_desc *tool, const jobject *args, const jobject *env, const char *digest, mcp_err *err);
int mcp_reject_unknown_schema(const struct mcp_tool_desc *tool, const jobject *args, mcp_err *err);
int mcp_grant_ok(const char *grant, const char *op_id, const char *tool, const char *digest);
void mcp_grant_reset(void);
void mcp_digest_args(const char *raw, int n, char out[65]);

int mcp_dispatch_tool(const char *name, const jobject *args, const char *raw_args, int raw_len,
                      mcp_out *result, mcp_err *err);
const struct mcp_tool_desc *mcp_find_tool(const char *name);
void mcp_refresh_identity(void);
extern int atoi(const char *s);

int mcp_svc_device(const char *name, const jobject *args, mcp_out *r, mcp_err *err);
int mcp_svc_fs(const char *name, const jobject *args, mcp_out *r, mcp_err *err);
int mcp_svc_canon(const char *name, const jobject *args, mcp_out *r, mcp_err *err);
int mcp_svc_capture(const char *name, const jobject *args, mcp_out *r, mcp_err *err);
int mcp_svc_liveview(const char *name, const jobject *args, mcp_out *r, mcp_err *err);
int mcp_svc_ram(const char *name, const jobject *args, mcp_out *r, mcp_err *err);
int mcp_svc_sensors(const char *name, const jobject *args, mcp_out *r, mcp_err *err);
int mcp_svc_ml_config(const char *name, const jobject *args, mcp_out *r, mcp_err *err);
int mcp_svc_update(const char *name, const jobject *args, mcp_out *r, mcp_err *err);
int mcp_svc_power(const char *name, const jobject *args, mcp_out *r, mcp_err *err);
int mcp_svc_ui(const char *name, const jobject *args, mcp_out *r, mcp_err *err);
int mcp_svc_diag(const char *name, const jobject *args, mcp_out *r, mcp_err *err);

/* Platform adapter */
int plat_now_ms(void);
uint32_t plat_unix_time(void);
int plat_task_max(void);
int plat_cpu_percent(int *percent);
int plat_aperture_range(int *min, int *max);
/* Asserts and crashes since the camera started. canon is -1 without rawusb.mo, which counts them. */
void plat_fault_counts(int *canon, int *ml);
/* Drive letter of the card that holds ML. */
char mcp_ml_drive(void);
/* The card ML started from, 0 when unknown. */
char plat_ml_drive(void);
/* rawusb.mo writes the card and loads probes. apply returns 1 when it is done. */
int plat_rawusb_ready(void);
uint32_t plat_rawusb_crc(const uint8_t *data, uint32_t len);
int plat_rawusb_apply(const uint8_t *data, uint32_t len, uint32_t page);
int plat_task_at(int id, char *name, int ncap, uint32_t *pri, uint32_t *state, uint32_t *wait_id);
void mcp_media_bump(void);
void plat_identity(char *model, int mcap, char *serial, int scap, char *fw, int fcap,
                   char *mlver, int mlcap, char *build, int bcap, char *boot, int bootcap);
void plat_state(char *conn, char *mode, char *lv, char *activity, char *power,
                int *revision, int *sample_ms);
int plat_is_recording(void);
int plat_lv_on(void);
int plat_lv_geometry(int *w, int *h, int *pitch, char *fmt, int fcap);
/* Why no Live View frame can be mapped now, or NULL when one should be. */
const char *plat_lv_unmapped_reason(void);
int plat_battery_bars(int *bars);           /* 0 empty to 4 full */
/* The camera's screen, buttons and touch (ui_remote.c). */
#define MCP_UI_W 720
#define MCP_UI_H 480
struct mcp_ui_state { int menu, ml, tab, gui_mode, display; };
void plat_ui_state(struct mcp_ui_state *s);
const char *plat_ui_refused(void);
int plat_ui_recent(void);                   /* a remote button in the last seconds */
int plat_ui_button(int press, int release);
int plat_ui_tap(int x, int y);
int plat_ui_screen(uint32_t *out, int cap, uint32_t *hash);
void mcp_ui_drop_shot(void);
int plat_photo_job(void);                   /* Canon's open picture job, 0 when none */
int plat_battery_percent(int *pct);
int plat_efic_temp(int *raw);
/* Returns 0 and writes Celsius only when a validated conversion exists. */
int plat_efic_temp_c(int *celsius);
int plat_restart(void);
int plat_shutter_lines(int sw1, int sw2, int hold_ms);
int plat_lens_focal_mm(int *mm);
int plat_lens_focus_cm(int *cm);
int plat_shutter_count(int *count);
int plat_shutter_count_lv(int *count);
/* 1 when plat_shutter_count advances with each shot, so it can confirm a capture. */
int plat_shutter_count_per_shot(void);
int plat_remaining_shots(int *count);
int plat_shooting_free(uint64_t *bytes);
int plat_free_mem(void);
/* *reason is NULL and *free_bytes is valid on success. Otherwise *reason is a
 * static "busy", "invalid", or "unsupported model" and *free_bytes is unused.
 * *quality is always the raw pic_quality value. No allocation and no writes. */
void plat_shoot_pool(uint32_t *free_bytes, const char **reason, int *quality);
int plat_writes_unlocked(void);
void plat_set_writes_unlocked(int on);
int plat_profile(void);
void plat_set_profile(int p);
/* Loaded once per module/simulator lifetime, before serving requests. */
#define MCP_GRANT_KEY_SIZE 32
int plat_read_grant_key(uint8_t *dst);
void mcp_load_grant_key(void);
void mcp_clear_grant_key(void);
void mcp_hide_grant_key(uint8_t *copy, const uint8_t *from, uint32_t n);
const uint8_t *mcp_session_key(void);
#define MCP_GRANT_KEY_PATH "/ML/SETTINGS/MCP.KEY"

int plat_fs_present(const char *volume);
int plat_fs_space(const char *volume, uint64_t *free_bytes, uint64_t *total_bytes, int *writable, uint32_t *generation);
int plat_fs_stat(const char *native, int *is_dir, uint32_t *size, uint32_t *mtime, uint32_t *attr);
int plat_fs_probe(const char *native, int *is_dir, uint32_t *size);
int plat_fs_list(const char *native, int index, char *name, int ncap, int *is_dir, uint32_t *size, uint32_t *mtime);
typedef void (*mcp_entry_fn)(void *ctx, const char *name, int dir, uint32_t size, uint32_t mtime);
/* A zero visit budget means only the returned-entry limit applies. */
int plat_fs_walk(const char *native, int start, int limit, int ncap, int budget,
                 mcp_entry_fn visit, void *ctx, int *has_more, int *walked);
/* One directory walk: fill up to `limit` entries starting at 0-based `start`.
 * `names` holds `limit` consecutive buffers of `ncap` bytes each.
 * Returns filled count, or -1 on failure. *has_more is set when more remain.
 * *walked, if set, is the number of directory entries consumed from `start`,
 * including names that did not fit. The next page starts at start + walked. */
int plat_fs_list_page(const char *native, int start, int limit,
                      char *names, int ncap,
                      int *is_dir, uint32_t *size, uint32_t *mtime,
                      int *has_more, int *walked);
int plat_fs_mkdir(const char *native);
int plat_fs_create(const char *native, int exclusive);
int plat_fs_read(const char *native, uint32_t offset, uint8_t *buf, uint32_t len, uint32_t *got);
int plat_fs_write_all(const char *native, const uint8_t *buf, uint32_t len);
int plat_fs_write_chunk(const char *native, uint32_t offset, const uint8_t *buf, uint32_t len);
int plat_fs_remove(const char *native);
int plat_fs_rename(const char *src, const char *dst);
int plat_fs_copy(const char *src, const char *dst);
int plat_fs_exists(const char *native);

void *plat_alloc(uint32_t n);
void plat_free(void *p);

int plat_setting_count(void);
int plat_setting_desc(int i, char *key, int kcap, char *group, int gcap, char *type, int tcap, int *writable);
int plat_setting_get(const char *key, char *value, int vcap);
/* Returns 0 when applied, -1 when refused before any change,
 * MCP_SETTING_UNKNOWN when the request was sent but not confirmed and
 * MCP_SETTING_BUSY when an earlier change is still undelivered. */
int plat_setting_set(const char *key, const char *value);
#define MCP_SETTING_UNKNOWN (-3)
#define MCP_SETTING_BUSY (-4)

/* PROP_VIDEO_MODE words: 0 mode, 1 size, 2 rate x100, 3 GOP, 4 special,
 * 5 compression, 6 container, 7 IPB Light. */
#define MCP_MOVIE_WORDS 8
int mcp_movie_format_apply(const char *name, const uint32_t current[MCP_MOVIE_WORDS],
                           int pal, uint32_t next[MCP_MOVIE_WORDS]);
int mcp_on_off(const char *value); /* "on" 1, "off" 0, else -1 */
int mcp_movie_is_hfr(const uint32_t block[MCP_MOVIE_WORDS]); /* 100 or 119.88 fps */
int mcp_movie_format_name(const uint32_t block[MCP_MOVIE_WORDS], char *out, int cap);
int plat_mode_get(char *photo_video, int pvc, char *exposure, int exc, char *selector, int sc);
/* 0 when the camera reports the mode, else -1 (not sent), MCP_SETTING_UNKNOWN
 * or MCP_SETTING_BUSY. */
int plat_mode_set(const char *mode);
int plat_exposure_set(const char *mode);
int plat_photo_capture(int autofocus, char *file_out, int fcap);
/* Which step of the last plat_photo_capture left no file; empty when one was found. */
const char *plat_capture_diag(void);
void plat_delay_ms(int ms);
/* Both return 0 for confirmed, positive for pending, negative for refused. */
int plat_video_start(void);
int plat_video_start_poll(void);
int plat_video_stop(void);
/* Non-NULL when video_start must not post the record button. */
const char *plat_video_block_reason(void);
const char *movie_start_block(int movie, int lv, int paused, int menu,
                              int halfshutter, int ui_locked);
enum { MOVIE_STOP_WAIT = 0, MOVIE_STOP_POST = 1, MOVIE_STOP_DONE = 2 };
int movie_stop_action(int recording, int rec_age_ms, int posts, int since_post_ms);
int movie_start_result(int recording, int since_post_ms);
enum { MOVIE_REC_NONE = 0, MOVIE_REC_CANON = 1, MOVIE_REC_RAW = 2 };
const char *movie_backend_block(int want, int raw_on, int fhd25, int uhd25, int other_card);
int movie_raw_stop_action(int recording, int rec_age_ms, int posts, int since_post_ms, int still_wanted);
int movie_split_clip(const char *logical);
int movie_raw_name(char *out, int cap, int second_of_day, int number);
/* Which recorder runs now, and why the wanted one cannot start (or NULL). */
int plat_video_recorder(void);
const char *plat_video_backend_block(int want);
/* ML RAW accepted the stop and is still writing its buffers. */
int plat_video_saving(void);
void plat_last_clip(char *out, int cap);
/* "cf" or "sd" when the last clip's card is known, else 0. */
const char *plat_clip_volume(const char *logical);
void mcp_saved_volume(const char *logical, char *dest, int cap);
int plat_lv_enable(void);
int plat_lv_disable(void);
int plat_lv_frame(uint8_t *buf, int cap, int *len, int *w, int *h, char *fmt, int fcap, int *truncated, int *pitch);
/* Canon's main RAM, read only. 0 if the range is not plain memory. */
const uint8_t *plat_main_ram(uint32_t address, uint32_t length);
int plat_display_set(int enabled);
int plat_display_observed(void);
int plat_autosleep_timeout(int *seconds);
int plat_movie_observed(int *movie, int *resolution, int *fps);
int plat_focus_af(int timeout_ms, int *confirmed, int *waited_ms, int *applied_ms);
/* size 1..3. done counts sent requests, confirmed counts replies.
 * 0 all sent, -1 none sent, -2 interrupted, -3 time budget reached. */
int plat_focus_drive(int near, int steps, int size, int *done, int *confirmed);
const char *plat_focus_drive_block(void);
extern volatile unsigned mcp_focus_done_events;
int plat_powersave(int prohibit);
int plat_raw_frame_size(void);
int plat_playback_active(void);
int plat_raw_copy(uint8_t *buf, int cap, int *len, int *w, int *h, int *pitch, int *bpp, int *truncated);
int plat_raw_meta(int *black, int *white, uint32_t *cfa, int area[4]);
int plat_ml_setting_count(void);
int plat_ml_setting_desc(int i, char *key, int kcap, int *value, int *defv);
int plat_ml_setting_get(const char *key, int *value);
int plat_ml_setting_set(const char *key, int value);
int plat_ml_setting_save(void);
/* One ML menu entry as it is now. Zero it for the first entry; at_* keep the place. */
typedef struct {
    const void *at_menu, *at_entry;
    const char *menu, *name;
    const char *const *choices;     /* choices[0] is min */
    int value, min, max;
    uint8_t number;     /* priv points to an int */
    uint8_t handler;    /* has a select function */
    uint8_t starts;     /* that function starts a task or opens a submenu */
    uint8_t action;     /* shown as an action or submenu */
    uint8_t hidden, draws;          /* draws: a function of its module makes the text */
    uint8_t own, modules;           /* in the MCP menu, the module manager */
    uint8_t mark;       /* SCRIPT_SET_ from menu.h: 0 auto, 1 yes, 2 no */
} mcp_menu_item;
int plat_raw_standby_ending(void);          /* ends the RAW standby and holds it off for 10 s; 1: not ended yet */
int plat_ml_menu_row(const char *menu, const char **in, const char **name);
int mcp_menu_own(const void *priv);         /* one of the MCP menu's own variables */
int plat_ml_menu_next(mcp_menu_item *it);   /* 0 at the end */
int plat_ml_menu_text(const char *menu, const char *entry, char *text, int cap);
int plat_ml_menu_write(const char *menu, const char *entry, int value);     /* 1 = ML took it */
int plat_ml_menu_recording(void);
int plat_ml_config(const char *key);     /* a saved ML setting, 0 when its module is absent */
const char *mcp_menu_why(const mcp_menu_item *it, int same_name);   /* 0 = a host may set it */
enum { ML_RUN_MAKE, ML_RUN_STOP, ML_RUN_PRECAPTURE, ML_RUN_HDR, ML_RUN_HDR_CANCEL, ML_RUN_HFR };
const char *plat_ml_menu_run(int action);   /* 0 = done, else why it was refused */
/* Dot-Tune module; below 0 = reason, see plat_afma_reason */
#define MCP_AFMA_SCORES 41
typedef struct {
    int known, mode, wide, tele, all, scan, result, passes;
    int8_t score[MCP_AFMA_SCORES];
} mcp_afma;
int plat_afma_get(mcp_afma *out);
int plat_afma_set(int mode, int wide, int tele, int all);
int plat_dottune(int start);
int plat_halfpress(int hold_ms, int *seen);
int plat_module_count(void);
int plat_module_desc(int i, char *name, int ncap, int *enabled, int *loaded);
int plat_module_set_enabled(const char *name, int enabled);
int plat_is_fake(void);
const char *plat_backend_name(void);
const char *plat_unavailable_reason(const char *tool);

extern int mcp_state_revision;
/* Bumped before every mutating tool call or bulk write, so a cached file
 * check can tell whether this service may have changed the card since. */
extern uint32_t mcp_mutation_seq;
extern char mcp_device_id[32];
extern char mcp_boot_id[32];
extern char mcp_lease_id[32];
extern uint32_t mcp_lease_challenge;
extern int mcp_lease_active;
extern mcp_ram mcp_rams[MCP_RAM_OBJS];
extern mcp_handle mcp_handles[MCP_HANDLES];
extern mcp_job mcp_jobs[MCP_JOBS];
/* Allocated at HELLO and freed when the lease ends; NULL while no host is connected. */
extern mcp_slot *mcp_slots;
void mcp_slots_free(void);
/* Frees the slots unless one holds a reply the host has not acknowledged yet. */
void mcp_slots_free_unowed(void);
int mcp_schema_expand(const char *src, char *dst, int cap);
void mcp_put_schema(mcp_out *o, const char *src);
extern mcp_event mcp_events[MCP_EVENTS];
extern int mcp_event_head;
extern int mcp_event_count;
extern int mcp_event_overflow;
extern uint32_t mcp_next_id;
extern mcp_nonce mcp_nonces[MCP_NONCE];
extern int mcp_keepawake_until;
extern char mcp_keepawake_id[MCP_ID_MAX];
extern int mcp_powersave_permit_pending;
void mcp_apply_powersave_permit(void);
extern int mcp_watch_interval;
extern int mcp_watch_last_ms;
extern int mcp_watch_active;
extern char mcp_watch_id[MCP_ID_MAX];
extern char mcp_watch_ids[8][32];
extern int mcp_watch_n;
extern int mcp_stream_active;
extern char mcp_stream_id[MCP_ID_MAX];
extern uint32_t mcp_stream_seq;
extern int mcp_update_used;
extern int mcp_update_stale;
extern char mcp_update_id[MCP_ID_MAX];
extern char mcp_update_state[32];
extern char mcp_update_plan[65];
extern uint32_t mcp_update_bytes;
extern char mcp_logs[MCP_LOGS][96];
extern int mcp_log_head;
extern int mcp_log_count;
extern int mcp_log_dropped;

void mcp_log(const char *msg);
void mcp_audit(const char *tool, const char *outcome, int profile);
void mcp_bump_revision(void);
uint32_t mcp_alloc_id(void);

#endif
