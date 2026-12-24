#pragma once
#include "dryos.h"
struct menu_display_info { int x; };
struct menu_entry { const char *name, *help, *help2; void *priv; int max; const char **choices; void (*select)(void *, int); void (*update)(struct menu_entry *, struct menu_display_info *); struct menu_entry *children; };
#define MENU_EOL { 0 }
#define CHOICES(...) (const char *[]){ __VA_ARGS__ }
#define MENU_SELECT_FUNC(f) void f(void *priv, int delta)
#define MENU_UPDATE_FUNC(f) void f(struct menu_entry *entry, struct menu_display_info *info)
#define MENU_SET_VALUE(...) printf(__VA_ARGS__)
#define MENU_SET_HELP(...) printf(__VA_ARGS__)
#define MENU_SET_WARNING(l, ...) printf(__VA_ARGS__)
#define UILOCK_EVERYTHING 1
#define UILOCK_NONE 0
extern struct menu_entry *menu; extern int ui; void task_create(const char *n, int p, int s, void (*f)(void *), void *a);
static inline void menu_add(const char *n, struct menu_entry *m, int c) { menu = m; }
static inline void menu_remove(const char *n, struct menu_entry *m, int c) { menu = 0; }
static inline void gui_stop_menu(void) {} static inline int gui_menu_shown(void) { return 0; } static inline void gui_uilock(int x) { ui = x; }
