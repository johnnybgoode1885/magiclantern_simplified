#include "../bracket.h"
static int bracket_test(void)
{
    for (int base = 0; base <= 255; base++)
    for (int ev = 0; ev <= 7; ev++)
    {
        struct bracket_pair p = bracket_targets(base,ev);
        if (ev == 0 || ev > 6 || base-8*ev < 16 || base+8*ev > 160)
        {
            if (p.dark || p.bright) return 1;
        }
        else if (p.dark + p.bright != 2*base || p.dark-p.bright != 16*ev)
            return 2;
    }
    return 0;
}
#ifndef EMBEDDED_TEST
int main(void) { return bracket_test(); }
#endif
