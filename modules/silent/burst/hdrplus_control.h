#ifndef HDRPLUS_CONTROL_H
#define HDRPLUS_CONTROL_H

/* Serialize the two-file command, last-burst command and USB requests. */
extern volatile int hdrplus_running;
extern volatile int hdrplus_cancelled;
extern int hdrplus_first_number;
int hdrplus_claim(void);
int night_space(const char *path, uint64_t *bytes);
void night_written(const char *path, uint64_t bytes);
MENU_SELECT_FUNC(hdrplus_pair_start);

/* The module does not otherwise need the platform's preprocessor flags. */
int task_create_optional(const char *name, uint32_t priority, uint32_t stack_size,
                         void (*entry)(void *), void *arg);
#endif
