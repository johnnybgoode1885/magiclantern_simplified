// 5D4 AFMA constants. Same property and layout as the 5D3.
// FE4B709C sets bytes 2 and 3, FE4B70B8 byte 5, FE4B7084 byte 0.
// Every setter sends the 16-byte block through FE4A5262.

#define PROP_AFMA 0x80040027

static int8_t afma_buf[0x10];
#define AFMA_MODE           afma_buf[0x0]
#define AFMA_PER_LENS_WIDE  afma_buf[0x2]
#define AFMA_PER_LENS_TELE  afma_buf[0x3]
#define AFMA_ALL_LENSES     afma_buf[0x5]
