/* GPL. Share the queue and lifetime rules with the diagnostic probe. */
#include "sender.h"
#ifndef RAW4_TEST
MODULE_INFO_START()
    MODULE_INIT(raw4_init)
    MODULE_DEINIT(raw4_deinit)
MODULE_INFO_END()
#endif
