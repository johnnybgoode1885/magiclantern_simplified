#ifndef USB_ONLY_LJ_H
#define USB_ONLY_LJ_H
/* Internal named callback. No address or codec option comes from the host.
 * The bridge owns the lease until both producer and consumer release it. */
#define USB_ONLY_EVENT "5d4_lj_usb_v1"
#define USB_ONLY_ABI 0x554c4a01u
struct usb_only_request {
    unsigned abi, accepted;
    int (*publish)(unsigned event, const void *block, unsigned bytes, unsigned gap);
};
#endif
