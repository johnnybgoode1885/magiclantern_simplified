#ifndef _usb_hold_h_
#define _usb_hold_h_

void usb_hold_prepare(void);
void usb_hold_install(void);
void usb_hold_task(void *unused);

#endif
