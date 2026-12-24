/* Just enough of ML for a PC build of long_mov.c */
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define COUNT(x) ((int)(sizeof(x) / sizeof((x)[0])))
extern int __recording, __recording_custom, shooting_mode, lv, ml_movie, irq_off;
#define RECORDING (__recording || __recording_custom)
#define SHOOTMODE_MOVIE 0x14
#define LVMS_ENABLE_MOVIE 2
static inline int is_movie_mode(void) { return ml_movie; }
static inline uint32_t cli(void) { return irq_off++; }
static inline void sei(uint32_t old) { irq_off = old; }
int is_camera(const char *model, const char *fw);
#define CONFIG_INT(name, var, value) int var = value
#define PROP_HANDLER(id) static void prop_##id(uint32_t *buf)
struct menu_display_info { char value[64]; int warning_level; char warning[256]; };
struct menu_entry { const char *name; int *priv; int max; const char **choices;
    void (*update)(struct menu_entry *, struct menu_display_info *); const char *help, *help2;
    struct menu_entry *children; };
#define MENU_EOL { .priv = (void *) -1 }
#define CHOICES(...) (const char *[]) { __VA_ARGS__ }
#define MENU_UPDATE_FUNC(f) void f(struct menu_entry *entry, struct menu_display_info *info)
enum { MENU_WARN_NONE, MENU_WARN_INFO, MENU_WARN_ADVICE, MENU_WARN_NOT_WORKING };
#define MENU_SET_VALUE(...) snprintf(info->value, sizeof(info->value), __VA_ARGS__)
#define MENU_SET_WARNING(level, ...) do { (void) entry; if ((level) > info->warning_level) { \
    info->warning_level = (level); snprintf(info->warning, sizeof(info->warning), __VA_ARGS__); } } while (0)
void menu_add(const char *tab, struct menu_entry *e, int n);
void menu_remove(const char *tab, struct menu_entry *e, int n);
#define MODULE_INFO_START() 
#define MODULE_INFO_END()
#define MODULE_INIT(f) static unsigned (*const init_)(void) = f;
#define MODULE_DEINIT(f) static unsigned (*const deinit_)(void) = f;
#define MODULE_CBRS_START()
#define MODULE_CBRS_END()
#define MODULE_CBR(type, f, arg) static unsigned (*const tick_)(unsigned) = f;
#define MODULE_PROPHANDLERS_START()
#define MODULE_PROPHANDLERS_END()
#define MODULE_PROPHANDLER(id)
#define MODULE_CONFIGS_START()
#define MODULE_CONFIGS_END()
#define MODULE_CONFIG(v)
