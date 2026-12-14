/* Fixed read-only snapshot for legacy rawusb upgrade. No user paths. */
#define CONFIG_5D4
#include "dryos.h"
#include "propvalues.h"
#include "fio-ml.h"
#include "../rawusb/rawprobe.h"
const uint32_t rawprobe_abi = RAWUSB_PROBE_ABI;
static const char *const files[] = {
    "ML/MODULES/rawusb.bak", "ML/MODULES/rawusb.mo", "ML/MODULES/5D4_133.sym"
};
static const char *const flags[] = {
    "ML/SETTINGS/rawusb.en", "ML/SETTINGS/usbstor.en", "ML/SETTINGS/usbmode.en",
    "ML/SETTINGS/usbbnch.en", "ML/MODULES/rawusb.tmp"
};
static uint8_t data[65536] __attribute__((aligned(64)));
static unsigned index_file, offset, length;
void rawprobe_run(uint32_t r[4])
{
    memset(r, 0, 16);
    if (offset < length) {
        unsigned n = length-offset;
        memcpy(r, data+offset, n < 16 ? n : 16);
        offset += 16;
        return;
    }
    if (index_file == COUNT(files)) {
        uint32_t size;
        r[0] = 0x53415645;
        for (unsigned i=0; i<COUNT(flags); i++)
            if (!FIO_GetFileSize(flags[i], &size)) r[1] |= 1u<<i;
        return;
    }
    const char *name = files[index_file];
    uint32_t size;
    if (FIO_GetFileSize(name, &size) || !size || size > sizeof(data) ||
        read_file(name, data, size) != size) return;
    uint32_t crc = ~0u;
    for (unsigned i=0; i<size; i++) {
        crc ^= data[i];
        for (unsigned j=0;j<8;j++) crc=(crc>>1)^((crc&1)?0xedb88320u:0u);
    }
    offset = 0;
    length = size;
    r[0]=0x4241434b;
    r[1]=index_file++;
    r[2]=size;
    r[3]=~crc;
}
