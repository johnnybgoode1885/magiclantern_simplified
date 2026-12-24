/* Host test for the 5D4 file prefix and the read-only microadjustment.
 * Build with check_names.sh. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define CONFIG_5D4
#define CONFIG_AFMA_WIDE_TELE
#define PROP_HANDLER(id) static void on_##id(uint32_t *buf, unsigned len)
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define COERCE(x, lo, hi) ((x) < (lo) ? (lo) : (x) > (hi) ? (hi) : (x))
#define ASSERT assert
enum { AFMA_MODE_AUTODETECT = -1, AFMA_MODE_DISABLED, AFMA_MODE_ALL_LENSES, AFMA_MODE_PER_LENS,
       AFMA_MODE_PER_LENS_WIDE = 0x102, AFMA_MODE_PER_LENS_TELE = 0x202 };
static int movie;
static int is_movie_mode(void) { return movie; }
static int pic_quality, ml_shutdown_requested, writes;
static int cli(void) { return 0; }
static void sei(int x) { (void)x; }
static int rand(void) { return 1; }
static void msleep(int ms) { (void)ms; }
static void lens_wait_readytotakepic(int t) { (void)t; }
static void prop_request_change(unsigned p, const void *d, unsigned n) { (void)p; (void)d; (void)n; writes++; }
static int prop_request_change_wait(unsigned p, const void *d, unsigned n, int t)
{ (void)t; prop_request_change(p, d, n); return 1; }
#include "names.inc"

int main(void)
{
    /* synthetic values in the layout of the block at 0xB310, slot 2 selected */
    uint32_t b[4] = {0};
    memcpy(b, "AB1C", 5); on_PROP_FILE_PREFIX(b, 8);
    assert(!strcmp(get_file_prefix(), "AB1C"));
    memcpy(b, "XYZ_", 5); on_PROP_USER_FILE_PREFIX(b, 8);
    memcpy(b, "IMG\0", 5); on_PROP_USER_FILE_PREFIX_2(b, 8);
    b[0] = 2; on_PROP_SELECTED_FILE_PREFIX(b, 4);
    pic_quality = 0x4060000; assert(!strcmp(get_file_prefix(), "IMGL"));
    movie = 1; assert(!strcmp(get_file_prefix(), "IMG_")); movie = 0;
    pic_quality = 0x4060001; assert(!strcmp(get_file_prefix(), "IMGM"));
    pic_quality = 0x3010200; assert(!strcmp(get_file_prefix(), "IMGS"));
    b[0] = 1; on_PROP_SELECTED_FILE_PREFIX(b, 4);
    assert(!strcmp(get_file_prefix(), "XYZ_"));
    b[0] = 0; on_PROP_SELECTED_FILE_PREFIX(b, 4);
    assert(!strcmp(get_file_prefix(), "AB1C"));
    memset(b, 'X', 16); on_PROP_USER_FILE_PREFIX(b, 16);
    assert(!memcmp(user_prefix[0], "XXXXXXX", 8) && !strcmp(user_prefix[1], "IMG"));
    assert(file_prefix_set("ABCD") == 0 && writes == 0);

    int8_t a[16] = {2, 0, -3, 5, 0, 7};
    set_afma(4, AFMA_MODE_ALL_LENSES);
    assert(writes == 0);
    on_PROP_AFMA((uint32_t *)a, 16);
    assert(get_afma(AFMA_MODE_PER_LENS_WIDE) == -3 && get_afma(AFMA_MODE_PER_LENS_TELE) == 5);
    assert(get_afma(AFMA_MODE_ALL_LENSES) == 7 && get_afma_mode() == 2 && get_afma_max() == 20);
    set_afma(4, AFMA_MODE_ALL_LENSES); set_afma_mode(0); afma_halfpress(1);
#ifdef CONFIG_5D4_AFMA_WRITES
    assert(writes == 2 && get_afma(AFMA_MODE_ALL_LENSES) == 4 && get_afma_mode() == 0);
#else
    assert(writes == 0 && get_afma(AFMA_MODE_ALL_LENSES) == 7 && get_afma_mode() == 2);
#endif
    puts("PASS names and microadjustment");
}
