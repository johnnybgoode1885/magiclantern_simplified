/* rawusb.mo functions for other modules. Import them weakly: rawusb is optional. */
#ifndef _rawusb_h_
#define _rawusb_h_

#include <stdint.h>

#define RAWUSB_UPLOAD 0x52415720
#define RAWUSB_UPDATE 0x52415721
#define RAWUSB_RELOAD_PROBE 0x52415725

/* Canon asserts since rawusb was loaded. */
unsigned rawusb_assert_count(void);
uint32_t rawusb_crc32(const uint8_t *data, unsigned int size);
/* Takes the data an upload to that page carries, with the same rules. Call it
 * from a task, never from a PTP handler. 1 = done, 0 = refused or undone. */
int rawusb_apply(const uint8_t *data, unsigned size, uint32_t page);

#endif
