/* SPDX-License-Identifier: GPL-2.0-or-later */
/* One serialized Bulk-Only Transport LUN. Caller owns transfer buffers.
 * Implementers provide a fixed-size, exclusively owned virtual image.
 * Never point this at a live filesystem's raw block device. */
#ifndef ML_USBSTOR_BOT_H
#define ML_USBSTOR_BOT_H
#include <stdint.h>

#define BOT_SECTOR 512u

struct bot_medium {
    void *opaque;
    uint32_t sectors;
    int (*read)(void *opaque, uint32_t sector, uint8_t *buf, uint32_t count);
    /* NULL for read-only. Return nonzero only after the transfer succeeds. */
    int (*write)(void *opaque, uint32_t sector, const uint8_t *buf, uint32_t count);
    int (*flush)(void *opaque);
};

enum bot_phase { BOT_CBW, BOT_IN, BOT_OUT, BOT_CSW, BOT_RESET };
struct bot {
    struct bot_medium media;
    enum bot_phase phase;
    uint32_t tag, residue, left, lba;
    uint8_t small[64], size, status, key, asc, ascq;
    uint8_t removed, prevent, write, recovery;
};

int bot_init(struct bot *b, const struct bot_medium *media);
void bot_reset(struct bot *b);
/* Endpoint 0 class requests for interface zero. -1 = stall. */
int bot_class(struct bot *b, const uint8_t setup[8], uint8_t *reply);
/* One complete CBW transfer or one sector-aligned payload segment per call.
 * Return actual transfer length or -1 to halt the endpoint. An invalid CBW
 * requires reset recovery. Keep the subsequent 13-byte CSW separate. */
int bot_out(struct bot *b, const uint8_t *data, uint32_t length);
int bot_in(struct bot *b, uint8_t *data, uint32_t length);
#endif
