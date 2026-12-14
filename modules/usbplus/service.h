#ifndef USBPLUS_SERVICE_H
#define USBPLUS_SERVICE_H
#include "send.h"
int usb_files_register(void);
int usb_files_remove(void);
void usb_files_forget(void);
void usb_files_release(void);
int usb_files_enter(unsigned cmd);
void usb_files_leave(void);
#endif
