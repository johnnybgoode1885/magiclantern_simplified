#pragma once
#include "dryos.h"
#define MODULE_INFO_START()
#define MODULE_INIT(f) unsigned (*test_init)(void) = f;
#define MODULE_DEINIT(f) unsigned (*test_deinit)(void) = f;
#define MODULE_INFO_END()
#define MODULE_CONFIGS_START()
#define MODULE_CONFIG(x) int *test_config = &x;
#define MODULE_CONFIGS_END()
