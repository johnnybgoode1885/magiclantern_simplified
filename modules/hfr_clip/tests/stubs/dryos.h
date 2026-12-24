/* A small model of the camera for a PC build of hfr_clip.c */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#define HOST
#define COUNT(x) ((int)(sizeof(x) / sizeof((x)[0])))
extern uint8_t *mem;
#define R(a) (*(volatile uint32_t *)(mem + (uint32_t)(a)))
#define PTR(a) ((void *)(mem + (uint32_t)(a)))
extern int fault, lv, RECORDING, raw_lv, irq, half; extern uint32_t now_us;
#define FILE void
struct memSuite; struct memChunk;
void PUBLISH(uint32_t g, uint32_t rate, uint32_t scan, uint32_t index); void POST(uint32_t g, uint32_t event); int CANON_REQUEST(void *arg);
int raw_lv_is_enabled(void); void *lv_raw_get_buffer(void); void call(const char *name, int v); void msleep(int ms);
struct memSuite *shoot_malloc_suite(size_t n); void shoot_free_suite(struct memSuite *s);
struct memChunk *GetFirstChunkFromSuite(struct memSuite *s); struct memChunk *GetNextMemoryChunk(struct memSuite *s, struct memChunk *c);
int GetSizeOfMemoryChunk(struct memChunk *c); void *GetMemoryAddressOfMemoryChunk(struct memChunk *c);
static inline uint32_t get_us_clock(void) { return now_us; }
static inline uint32_t get_ms_clock(void) { return now_us / 1000; }
static inline uint32_t cli(void) { return irq++; }
static inline void sei(uint32_t old) { irq = old; }
static inline int is_movie_mode(void) { return 1; }
static inline int is_camera(const char *m, const char *f) { return 1; }
static inline const char *get_dcim_dir(void) { return "B:/DCIM/100EOS5D"; }
int get_numbered_file_name(const char *pattern, int nmax, char *out, int len);
FILE *FIO_CreateFile(const char *n); int FIO_WriteFile(FILE *f, const void *p, size_t n); void FIO_CloseFile(FILE *f); int FIO_RemoveFile(const char *n);
void NotifyBox(int t, char *fmt, ...); static inline void NotifyBoxHide(void) {}
static inline int get_halfshutter_pressed(void) { return half; }
