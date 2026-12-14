/* SPDX-License-Identifier: GPL-2.0-or-later */
/* One bulk stream, up to two independent SCSI units. Only a CBW can
 * select a unit. A data payload must never be treated as a new CBW. */
#ifndef USBSTOR_LUNS_H
#define USBSTOR_LUNS_H
#include "bot.h"
#include <string.h>
struct bot_bus {
    struct bot unit[2];
    unsigned count, selected;
};
static inline void bus_reset(struct bot_bus *bus)
{
    for (unsigned i=0;i<bus->count;i++) bot_reset(&bus->unit[i]);
    bus->selected=0;
}
static inline int bus_class(struct bot_bus *bus,const uint8_t *setup,uint8_t *reply)
{
    int rc=bot_class(&bus->unit[0],setup,reply);
    if (rc==1) *reply=bus->count-1;
    if (rc==0) bus_reset(bus);
    return rc;
}
static inline int bus_out(struct bot_bus *bus,const uint8_t *data,unsigned n)
{
    struct bot *b=&bus->unit[bus->selected];
    if (b->phase!=BOT_CBW) return bot_out(b,data,n);
    if (n!=31 || data[13]>=bus->count)
    {
        b->phase=BOT_RESET;
        return -1;
    }
    uint8_t cmd[31];
    memcpy(cmd,data,31);
    bus->selected=cmd[13];
    cmd[13]=0;
    return bot_out(&bus->unit[bus->selected],cmd,31);
}
static inline int bus_in(struct bot_bus *bus,uint8_t *dst,unsigned n)
{
    return bot_in(&bus->unit[bus->selected],dst,n);
}
#endif
