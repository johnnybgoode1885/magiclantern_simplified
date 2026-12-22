#define DPRAWLOG_SYNTHETIC
#include <assert.h>
#include <string.h>
#include "../gain_trial.h"

int main(void)
{
    for (unsigned field = 0; field < 4; field++) {
        struct gain_trial trial = { .phase = GAIN_PATCH, .field = field };
        uint32_t source[4], report[4];
        memcpy(source, gain_iso100, sizeof(source));
        memcpy(report, gain_iso100, sizeof(report));
        gain_begin(&trial, source, report, 3);
        assert(trial.changed && trial.slot == source + field);
        for (unsigned i = 0; i < 4; i++)
            assert(source[i] == (i == field ? gain_iso200[i] : gain_iso100[i]) && source[i] == report[i]);
        gain_end(&trial, 2, 1);
        assert(source[field] == gain_iso200[field]);
        gain_end(&trial, 3, 1);
        assert(trial.patch_complete && trial.ram_restored && !trial.slot);
        assert(memcmp(source, gain_iso100, sizeof(source)) == 0);
        gain_begin(&trial, source, source, 4);
        assert(trial.patch_cookie == 3 && !trial.slot);

        trial.phase = GAIN_STOCK;
        gain_begin(&trial, source, source, 1);
        gain_end(&trial, 1, 0);
        assert(!trial.stock_complete);
        gain_end(&trial, 1, 1);
        assert(trial.stock_complete);

        trial = (struct gain_trial){ .phase = GAIN_PATCH, .field = field };
        memcpy(report, gain_iso100, sizeof(report));
        report[(field + 1) % 4] ^= 1;
        gain_begin(&trial, source, report, 1);
        assert(!trial.changed);
        memcpy(report, gain_iso100, sizeof(report));
        gain_begin(&trial, source, report, 2);
        gain_restore_ram(&trial);
        assert(trial.ram_restored && !trial.patch_complete);
        assert(memcmp(source, gain_iso100, sizeof(source)) == 0);

        trial = (struct gain_trial){ .phase = GAIN_PATCH, .field = field };
        gain_begin(&trial, source, source, 2);
        source[field] = 0;
        gain_restore_ram(&trial);
        assert(source[field] == 0 && !trial.ram_restored);
    }
    return 0;
}
