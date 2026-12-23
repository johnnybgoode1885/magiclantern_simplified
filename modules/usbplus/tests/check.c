#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../selector.h"
struct ptp_context { void *handle; int (*send_data)(void *,void *,int,int,int,int,int); };
#include "../send.h"
static uint8_t bytes[9*1024*1024+1];
static unsigned offset, calls, fail;
static int send_mock(void *handle, void *buf, int part, int total, int a, int b, int c)
{
    assert(!handle && !a && !b && !c && buf == bytes + offset);
    assert(total == (offset ? 0 : (int)sizeof(bytes)));
    assert(part == (offset < (8<<20) ? (4<<20) : (1<<20)+1));
    offset += part;
    return ++calls == fail;
}
int main(void)
{
    struct usb_selector s = {0};
    assert(!usb_select_poll(&s, 1, 1, USB_FILES, 0));
    assert(!usb_select_poll(&s, 1, 1, USB_FILES, 3000));
    assert(usb_select_poll(&s, 1, 0, USB_FILES, 3001) == 1);
    assert(s.visible && s.cursor == USB_FILES);
    assert(usb_step(s.cursor, 1) == USB_DATA && usb_step(USB_PTP, -1) == USB_CAMERA_FS);
    assert(usb_valid_mode(-1) == USB_PTP && usb_valid_mode(USB_MODES) == USB_PTP);
    assert(!usb_select_poll(&s, 1, 0, USB_FILES, 8001) && s.visible);
    assert(!usb_select_poll(&s, 1, 0, USB_FILES, 9000));
    assert(usb_select_poll(&s, 0, 0, USB_FILES, 9200) == -1);
    assert(!usb_select_poll(&s, 1, 0, USB_DATA, UINT32_MAX-500));
    assert(usb_select_poll(&s, 1, 0, USB_DATA, 300) == 1 && s.cursor == USB_DATA);
    assert(usb_select_poll(&s, 0, 0, USB_DATA, 400) == -1);
    assert(usb_auto_poll(&s, 0, USB_FILES, 500) && s.connected && !s.visible);
    s = (struct usb_selector){0};
    assert(!usb_auto_poll(&s, 1, USB_FILES, 500) && usb_auto_poll(&s, 0, USB_FILES, 501));
    s = (struct usb_selector){0};
    assert(!usb_auto_poll(&s, 0, USB_RAMDISK, UINT32_MAX-500));
    assert(!usb_auto_poll(&s, 0, USB_RAMDISK, 2498) && usb_auto_poll(&s, 0, USB_RAMDISK, 2499));
    struct ptp_context ctx = {0, send_mock};
    assert(!usb_send_buffer(&ctx, bytes, 0));
    assert(usb_send_buffer(&ctx, bytes, sizeof(bytes)) && calls == 3 && offset == sizeof(bytes));
    offset = calls = 0;
    fail = 2;
    assert(!usb_send_buffer(&ctx, bytes, sizeof(bytes)) && calls == 2);
    puts("selector and synchronous sender passed");
}
