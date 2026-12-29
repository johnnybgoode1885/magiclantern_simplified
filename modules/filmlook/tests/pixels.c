/* Stream a deterministic preview of every built-in look, in saved order. */
#include <assert.h>
#include <stdio.h>
#define RD(addr) 0
#include "display.h"

#ifdef MODULE
film_grid film_card[70];
#endif
static uint32_t pixels[W*H], cache[262144], frame[PITCH/4*H];
static unsigned char scratch[729][3];

int main(void)
{
#ifdef MODULE
    assert(fread(film_card, 1, sizeof(film_card), stdin) == sizeof(film_card));
#endif
    uint32_t state = 43;
    for (unsigned i = 0; i < sizeof(frame); i++) {
        state = 1664525u * state + 1013904223u;
        ((unsigned char *)frame)[i] = state >> 24;
    }
    struct preview view = {.image = pixels, .table = cache};
    for (int i = 0; i < BUILTINS; i++) {
        if (i >= STOCKS) recipe_table(i-STOCKS, scratch);
        struct lut table = {9, i < STOCKS ? stocks[i].rgb : scratch};
        prepare(&view, table, 256, 0, 0);
        render(&view, frame, H, 0, 0);
        assert(fwrite(pixels, 1, sizeof(pixels), stdout) == sizeof(pixels));
    }
}
