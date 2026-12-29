/* Host validation. Optional inputs are a private ROM and prior RAM image. */
#include <stdio.h>
#include <assert.h>
#include "../../src/h264_reloc_5d4.h"
int main(int argc, char **argv)
{
    uint8_t source[H264_TEXT] = {0};
    for (unsigned i = 0; i < sizeof(h264_code)/4; i++) assert(!h264_code[i]);
    assert(!h264_relocate(source, 0xfe3b2000));
    if (argc == 1) return 0;
    assert(argc == 3);
    FILE *rom = fopen(argv[1], "rb"), *reference = fopen(argv[2], "rb");
    assert(rom && reference);
    assert(!fseek(rom, 0x3b2000, SEEK_SET));
    assert(fread(source, 1, sizeof(source), rom) == sizeof(source));
    assert(h264_relocate(source, 0xfe3b2000));
    uint8_t expected[sizeof(h264_code)];
    assert(fread(expected, 1, sizeof(expected), reference) == sizeof(expected));
    assert(fgetc(reference) == EOF);
    assert(!memcmp(expected, h264_code, sizeof(expected)));
    fclose(rom);
    fclose(reference);
    source[0x50f] = 0;
    assert(!h264_relocate(source, 0xfe3b2000));
    return 0;
}
