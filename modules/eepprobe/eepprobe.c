/* Read-only dump of the 5D4 sensor-board ("capture device") EEPROM.
 *
 * Firmware 1.3.3 only. Each byte is read with Canon's own factory routine
 * FE0A0AA8 (the body of FA_ReadEepromData): PowerOnCaptureDevice, SIO frame
 * 03 <addr> 00, PowerOffCaptureDevice, msleep(500), return the byte.
 * The write routine (FE0A0AE6 / FA_WriteEepromData) is deliberately not
 * referenced anywhere in this module.
 *
 * Driven by rawusb --probe-words; one PTP request per row:
 *   row 0: header  {0x45455030 'EEP0', status, sio_ready, capture_flag}
 *   rows 1..22:    {0xEE000000 | addr << 8 | count, 12 bytes little-endian}
 *   later rows:    {0xEEED0000 | bytes_read, 0, 0, 0}
 * status bit31 = refused (Live View, recording, wrong firmware or SIO not
 * initialised); bits 0..3 say which. Nothing is read when refused.
 * Synchronous only: no tasks, timers or callbacks remain. */
#include "dryos.h"
#include "propvalues.h"
#include "../rawusb/rawprobe.h"

const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;

/* FE0A0AA8, Thumb: uint16 read(uint8 address). Read path only. */
static uint32_t (*const canon_eeprom_read)(uint32_t) = (uint32_t (*)(uint32_t))0xfe0a0aa9;

/* Sanity check of the 1.3.3 ROM before calling into it:
 * FE0A092A..FE0A0931 = ldr r0,[r0]; uxtb r0,r0; b.w FE0A0AA8 */
#define ROM_WRAPPER   ((const volatile uint16_t *)0xfe0a092a)
#define ROM_READ_HEAD ((const volatile uint16_t *)0xfe0a0aa8)
#define SIO_READY     (*(const volatile uint32_t *)0x7518)  /* [0x7514+4], checked by FE4C9F20 */
#define CAPTURE_FLAG  (*(const volatile uint32_t *)0x4c9c)  /* [0x4C80+0x1C], gates the power routines */

enum { EEPROM_SIZE = 256, ROW_BYTES = 4, MAGIC = 0x45455030 };

static uint8_t data[EEPROM_SIZE];
#ifndef START_ADDR
#define START_ADDR 0
#endif
static unsigned int next_addr = START_ADDR, header_sent, refused;

static int rom_matches(void)
{
    return ROM_WRAPPER[0] == 0x6800 && ROM_WRAPPER[1] == 0xb2c0 &&
           ROM_WRAPPER[2] == 0xf000 && ROM_WRAPPER[3] == 0xb8bb &&
           ROM_READ_HEAD[0] == 0xb510 && ROM_READ_HEAD[1] == 0x4604;
}

void rawprobe_run(uint32_t result[4])
{
    if (!header_sent)
    {
        header_sent = 1;
        uint32_t status = 0;
        if (lv)              status |= 1;
        if (RECORDING)       status |= 2;
        if (!rom_matches())  status |= 4;
        if (!SIO_READY)      status |= 8;
        if (status)
        {
            status |= 0x80000000;
            refused = 1;
        }
        result[0] = MAGIC;
        result[1] = status;
        result[2] = SIO_READY;
        result[3] = CAPTURE_FLAG;
        return;
    }

    if (refused || next_addr >= EEPROM_SIZE || lv || RECORDING)
    {
        /* Diagnostics: where this module's imports resolved, and their values. */
        result[0] = 0xeeed0000 | next_addr | (refused << 15);
        result[1] = (uint32_t)&lv;
        result[2] = (uint32_t)lv;
        result[3] = (uint32_t)&__recording;
        return;
    }

    unsigned int addr = next_addr;
    unsigned int count = (EEPROM_SIZE - addr < ROW_BYTES ? EEPROM_SIZE - addr : ROW_BYTES);
    for (unsigned int i = 0; i < count; i++)
        data[addr + i] = canon_eeprom_read(addr + i) & 0xff;
    next_addr = addr + count;

    uint8_t row[ROW_BYTES] = {0};
    memcpy(row, &data[addr], count);
    result[0] = 0xee000000 | (addr << 8) | count;
    memcpy(&result[1], row, ROW_BYTES);
}
