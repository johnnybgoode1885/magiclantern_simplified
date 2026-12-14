// SPDX-License-Identifier: GPL-2.0
/*
 * Dedicated Linux SBC peripheral port. Feed whole or fragmented 640x360
 * YUYV frames into /dev/ml5d4uvc. The host sees a fixed-profile UVC 1.0
 * bulk webcam. No Canon-specific code or access to storage on this side.
 */
#include <linux/completion.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/sched/signal.h>
#include <linux/module.h>
#include <linux/usb/composite.h>
#include <linux/usb/video.h>
#include <linux/usb/uvc.h>
#include <linux/vmalloc.h>

#define WIDTH 640
#define HEIGHT 360
#define BYTES (WIDTH * HEIGHT * 2)
#define FPS 25
#define RATE (BYTES * FPS * 8)
#define INTERVAL (10000000 / FPS)
#define PAYLOAD 16384
#define DESC(x) ((struct usb_descriptor_header *)&(x))

static ushort vendor, product;
module_param(vendor, ushort, 0444);
module_param(product, ushort, 0444);
MODULE_PARM_DESC(vendor, "USB VID authorized for this peripheral");
MODULE_PARM_DESC(product, "USB PID for this peripheral");

static struct usb_device_descriptor device = {
	.bLength = USB_DT_DEVICE_SIZE, .bDescriptorType = USB_DT_DEVICE,
	.bcdUSB = cpu_to_le16(0x0200), .bcdDevice = cpu_to_le16(0x0100),
	.bDeviceClass = USB_CLASS_MISC, .bDeviceSubClass = 2, .bDeviceProtocol = 1,
	.bNumConfigurations = 1,
};
static struct usb_string names[] = {
	{ .s = "ML preview" }, { .s = "5D4 USB Webcam" }, { }
};
static struct usb_gadget_strings english = { .language = 0x0409, .strings = names };
static struct usb_gadget_strings *strings[] = { &english, NULL };

/* One function, VC interface 0, VS interface 1. No optional camera controls. */
static u8 iad[] = { 8, USB_DT_INTERFACE_ASSOCIATION, 0, 2, USB_CLASS_VIDEO, 3, 0, 0 };
static u8 vc[] = { 9, USB_DT_INTERFACE, 0, 0, 0, USB_CLASS_VIDEO, 1, 0, 0 };
DECLARE_UVC_HEADER_DESCRIPTOR(1);
DECLARE_UVC_INPUT_HEADER_DESCRIPTOR(1, 1);
DECLARE_UVC_FRAME_UNCOMPRESSED(1);

static struct uvc_camera_terminal_descriptor camera = {
	.bLength = sizeof(camera), .bDescriptorType = USB_DT_CS_INTERFACE,
	.bDescriptorSubType = UVC_VC_INPUT_TERMINAL, .bTerminalID = 1,
	.wTerminalType = cpu_to_le16(UVC_ITT_CAMERA), .bControlSize = 3,
};
static struct uvc_output_terminal_descriptor terminal = {
	.bLength = sizeof(terminal), .bDescriptorType = USB_DT_CS_INTERFACE,
	.bDescriptorSubType = UVC_VC_OUTPUT_TERMINAL, .bTerminalID = 2,
	.wTerminalType = cpu_to_le16(UVC_TT_STREAMING), .bSourceID = 1,
};
static struct UVC_HEADER_DESCRIPTOR(1) header = {
	.bLength = sizeof(header), .bDescriptorType = USB_DT_CS_INTERFACE,
	.bDescriptorSubType = UVC_VC_HEADER, .bcdUVC = cpu_to_le16(0x0100),
	.wTotalLength = cpu_to_le16(sizeof(header) + sizeof(camera) + sizeof(terminal)),
	.dwClockFrequency = cpu_to_le32(48000000), .bInCollection = 1, .baInterfaceNr = { 1 },
};
static u8 vs[] = { 9, USB_DT_INTERFACE, 1, 0, 1, USB_CLASS_VIDEO, 2, 0, 0 };
static struct uvc_format_uncompressed format = {
	.bLength = sizeof(format), .bDescriptorType = USB_DT_CS_INTERFACE,
	.bDescriptorSubType = UVC_VS_FORMAT_UNCOMPRESSED, .bFormatIndex = 1,
	.bNumFrameDescriptors = 1, .guidFormat = UVC_GUID_FORMAT_YUY2,
	.bBitsPerPixel = 16, .bDefaultFrameIndex = 1,
};
static struct UVC_FRAME_UNCOMPRESSED(1) frame = {
	.bLength = sizeof(frame), .bDescriptorType = USB_DT_CS_INTERFACE,
	.bDescriptorSubType = UVC_VS_FRAME_UNCOMPRESSED, .bFrameIndex = 1,
	.wWidth = cpu_to_le16(WIDTH), .wHeight = cpu_to_le16(HEIGHT),
	.dwMinBitRate = cpu_to_le32(RATE), .dwMaxBitRate = cpu_to_le32(RATE),
	.dwMaxVideoFrameBufferSize = cpu_to_le32(BYTES),
	.dwDefaultFrameInterval = cpu_to_le32(INTERVAL),
	.bFrameIntervalType = 1, .dwFrameInterval = { cpu_to_le32(INTERVAL) },
};
static struct uvc_color_matching_descriptor color = {
	.bLength = sizeof(color), .bDescriptorType = USB_DT_CS_INTERFACE,
	.bDescriptorSubType = UVC_VS_COLORFORMAT, .bColorPrimaries = 1,
	.bTransferCharacteristics = 1, .bMatrixCoefficients = 4,
};
static struct UVC_INPUT_HEADER_DESCRIPTOR(1, 1) input = {
	.bLength = sizeof(input), .bDescriptorType = USB_DT_CS_INTERFACE,
	.bDescriptorSubType = UVC_VS_INPUT_HEADER, .bNumFormats = 1,
	.wTotalLength = cpu_to_le16(sizeof(input) + sizeof(format) + sizeof(frame) + sizeof(color)),
	.bTerminalLink = 2, .bControlSize = 1,
};
static struct usb_endpoint_descriptor bulk = {
	.bLength = USB_DT_ENDPOINT_SIZE, .bDescriptorType = USB_DT_ENDPOINT,
	.bEndpointAddress = USB_DIR_IN, .bmAttributes = USB_ENDPOINT_XFER_BULK,
	.wMaxPacketSize = cpu_to_le16(512),
};
static struct usb_descriptor_header *descriptors[] = {
	DESC(iad), DESC(vc), DESC(header), DESC(camera), DESC(terminal), DESC(vs),
	DESC(input), DESC(format), DESC(frame), DESC(color), DESC(bulk), NULL
};

/* UVC 1.0 ends immediately before the 1.1 clock frequency field. */
#define CONTROL_BYTES offsetof(struct uvc_streaming_control, dwClockFrequency)
static const struct uvc_streaming_control profile = {
	.bmHint = cpu_to_le16(1), .bFormatIndex = 1, .bFrameIndex = 1,
	.dwFrameInterval = cpu_to_le32(INTERVAL),
	.dwMaxVideoFrameSize = cpu_to_le32(BYTES),
	.dwMaxPayloadTransferSize = cpu_to_le32(PAYLOAD),
};
static struct usb_ep *video;
static struct usb_request *tx;
static DEFINE_MUTEX(writer);
static DEFINE_SPINLOCK(state);
static DECLARE_COMPLETION(done);
static bool online, committed, opened;
static u8 fid, *pixels;
static unsigned int used, generation;
static unsigned long delivered, dropped;
module_param(delivered, ulong, 0444);
module_param(dropped, ulong, 0444);
MODULE_PARM_DESC(delivered, "Frames completely sent");
MODULE_PARM_DESC(dropped, "Frames skipped or aborted, including idle host periods");

static void accepted(struct usb_ep *ep, struct usb_request *req)
{
	unsigned long flags;

	spin_lock_irqsave(&state, flags);
	committed = online && !req->status && req->actual == CONTROL_BYTES &&
				!memcmp((u8 *)req->buf + 2, (const u8 *)&profile + 2, 6);
	generation++;
	spin_unlock_irqrestore(&state, flags);
}

static int setup(struct usb_function *f, const struct usb_ctrlrequest *ctrl)
{
	struct usb_composite_dev *cdev = f->config->cdev;
	struct usb_request *req = cdev->req;
	unsigned int size = le16_to_cpu(ctrl->wLength);
	unsigned int value = le16_to_cpu(ctrl->wValue);
	u8 *buf = req->buf;
	unsigned int n = CONTROL_BYTES;

	if (le16_to_cpu(ctrl->wIndex) != 1 || (value != 0x100 && value != 0x200))
		return -EOPNOTSUPP;
	if (ctrl->bRequestType == (USB_TYPE_CLASS | USB_RECIP_INTERFACE | USB_DIR_OUT)) {
		if (ctrl->bRequest != UVC_SET_CUR || size != n)
			return -EOPNOTSUPP;
		/* SET_CUR(PROBE) always negotiates back to the fixed profile. */
		if (value == 0x200)
			req->complete = accepted;
	} else if (ctrl->bRequestType == (USB_TYPE_CLASS | USB_RECIP_INTERFACE | USB_DIR_IN)) {
		switch (ctrl->bRequest) {
		case UVC_GET_CUR:
		case UVC_GET_MIN:
		case UVC_GET_MAX:
		case UVC_GET_DEF:
			memcpy(buf, &profile, n);
			break;
		case UVC_GET_RES:
			memset(buf, 0, n);
			break;
		case UVC_GET_INFO:
			buf[0] = 3;
			n = 1;
			break;
		case UVC_GET_LEN:
			buf[0] = n;
			buf[1] = 0;
			n = 2;
			break;
		default:
			return -EOPNOTSUPP;
		}
	} else {
		return -EOPNOTSUPP;
	}
	req->length = min(n, size);
	req->zero = req->length < size;
	return usb_ep_queue(cdev->gadget->ep0, req, GFP_ATOMIC);
}

static void sent(struct usb_ep *ep, struct usb_request *req)
{
	complete(&done);
}

/* The caller holds writer, so unbind cannot free tx. Never block a producer
 * indefinitely waiting for a closed webcam application to post a bulk read.
 */
static bool transmit(unsigned int start_generation)
{
	unsigned int pos = 0;
	u8 *buf = tx->buf;
	unsigned long flags;

	fid ^= UVC_STREAM_FID;
	while (pos < BYTES) {
		unsigned int n = min_t(unsigned int, PAYLOAD - 2, BYTES - pos);
		int ret;

		buf[0] = 2;
		buf[1] = UVC_STREAM_EOH | fid | (pos + n == BYTES ? UVC_STREAM_EOF : 0);
		memcpy(buf + 2, pixels + pos, n);
		tx->length = n + 2;
		reinit_completion(&done);
		spin_lock_irqsave(&state, flags);
		if (!online || !committed || generation != start_generation) {
			spin_unlock_irqrestore(&state, flags);
			return false;
		}
		ret = usb_ep_queue(video, tx, GFP_ATOMIC);
		spin_unlock_irqrestore(&state, flags);
		if (ret)
			return false;
		if (wait_for_completion_interruptible_timeout(&done, msecs_to_jiffies(250)) <= 0) {
			usb_ep_dequeue(video, tx);
			wait_for_completion(&done);
			return false;
		}
		if (tx->status || tx->actual != tx->length)
			return false;
		pos += n;
	}
	return true;
}

static int open_stream(struct inode *inode, struct file *file)
{
	int ret = 0;

	if (!(file->f_mode & FMODE_WRITE))
		return -EINVAL;
	mutex_lock(&writer);
	if (opened)
		ret = -EBUSY;
	else {
		pixels = vmalloc(BYTES);
		if (!pixels)
			ret = -ENOMEM;
		else {
			opened = true;
			used = 0;
		}
	}
	mutex_unlock(&writer);
	return ret;
}

static int close_stream(struct inode *inode, struct file *file)
{
	mutex_lock(&writer);
	vfree(pixels);
	pixels = NULL;
	opened = false;
	mutex_unlock(&writer);
	return 0;
}

static ssize_t push(struct file *file, const char __user *data, size_t len, loff_t *pos)
{
	static unsigned int start_generation;
	size_t pos_in = 0;
	ssize_t ret = 0;

	if (mutex_lock_interruptible(&writer))
		return -ERESTARTSYS;
	while (pos_in < len) {
		size_t count = min_t(size_t, len - pos_in, BYTES - used);

		if (!used)
			start_generation = READ_ONCE(generation);
		if (copy_from_user(pixels + used, data + pos_in, count)) {
			ret = -EFAULT;
			break;
		}
		used += count;
		pos_in += count;
		if (used == BYTES) {
			if (tx && READ_ONCE(committed) && transmit(start_generation))
				delivered++;
			else
				dropped++;
			used = 0;
			if (signal_pending(current))
				break;
		}
	}
	mutex_unlock(&writer);
	return pos_in ? (ssize_t)pos_in : ret;
}

static const struct file_operations fops = {
	.owner = THIS_MODULE, .open = open_stream, .release = close_stream, .write = push,
};
static struct miscdevice sink = {
	.minor = MISC_DYNAMIC_MINOR, .name = "ml5d4uvc", .fops = &fops, .mode = 0200,
};

static void disable(struct usb_function *f)
{
	unsigned long flags;
	bool enabled;

	spin_lock_irqsave(&state, flags);
	enabled = online;
	online = committed = false;
	generation++;
	spin_unlock_irqrestore(&state, flags);
	if (enabled)
		usb_ep_disable(video);
}

static int set_alt(struct usb_function *f, unsigned int intf, unsigned int alt)
{
	struct usb_gadget *g = f->config->cdev->gadget;
	int ret;

	if (alt || intf > 1 || g->speed != USB_SPEED_HIGH)
		return -EINVAL;
	if (intf == 0 || READ_ONCE(online))
		return 0;
	ret = config_ep_by_speed(g, f, video);
	if (ret)
		return ret;
	ret = usb_ep_enable(video);
	if (!ret)
		WRITE_ONCE(online, true);
	return ret;
}

static int bind_uvc(struct usb_configuration *c, struct usb_function *f)
{
	int ret;

	if (usb_interface_id(c, f) != 0 || usb_interface_id(c, f) != 1)
		return -ENODEV;
	bulk.bEndpointAddress = USB_DIR_IN;
	video = usb_ep_autoconfig(c->cdev->gadget, &bulk);
	if (!video)
		return -ENODEV;
	/* usb_ep_autoconfig chooses a full-speed default for bulk endpoints. */
	bulk.wMaxPacketSize = cpu_to_le16(512);
	input.bEndpointAddress = bulk.bEndpointAddress;
	ret = usb_assign_descriptors(f, NULL, descriptors, NULL, NULL);
	if (ret)
		return ret;
	tx = usb_ep_alloc_request(video, GFP_KERNEL);
	if (tx) {
		tx->buf = kmalloc(PAYLOAD, GFP_KERNEL);
		if (tx->buf) {
			tx->complete = sent;
			return 0;
		}
		usb_ep_free_request(video, tx);
		tx = NULL;
	}
	usb_free_all_descriptors(f);
	return -ENOMEM;
}

static void unbind_uvc(struct usb_configuration *c, struct usb_function *f)
{
	mutex_lock(&writer);
	kfree(tx->buf);
	usb_ep_free_request(video, tx);
	tx = NULL;
	usb_free_all_descriptors(f);
	mutex_unlock(&writer);
}

static struct usb_function webcam = {
	.name = "ml5d4uvc", .bind = bind_uvc, .unbind = unbind_uvc, .disable = disable,
	.set_alt = set_alt, .setup = setup,
};
static struct usb_configuration config = {
	.label = "5D4 preview", .bConfigurationValue = 1,
	.bmAttributes = USB_CONFIG_ATT_SELFPOWER, .MaxPower = 2,
};
static int configure(struct usb_configuration *c)
{
	return usb_add_function(c, &webcam);
}
static int bind_camera(struct usb_composite_dev *dev)
{
	int ret = usb_string_ids_tab(dev, names);

	if (ret)
		return ret;
	dev->desc.iManufacturer = names[0].id;
	dev->desc.iProduct = names[1].id;
	return usb_add_config(dev, &config, configure);
}
static struct usb_composite_driver driver = {
	.name = "ml5d4uvc", .dev = &device, .strings = strings,
	.max_speed = USB_SPEED_HIGH, .bind = bind_camera,
};
static int __init camera_init(void)
{
	int ret;

	if (!vendor || !product)
		return -EINVAL;
	device.idVendor = cpu_to_le16(vendor);
	device.idProduct = cpu_to_le16(product);
	ret = usb_composite_probe(&driver);
	if (ret)
		return ret;
	ret = tx ? misc_register(&sink) : -ENODEV;
	if (ret)
		usb_composite_unregister(&driver);
	return ret;
}
static void __exit camera_exit(void)
{
	misc_deregister(&sink);
	usb_composite_unregister(&driver);
}
module_init(camera_init);
module_exit(camera_exit);
MODULE_DESCRIPTION("ML 5D4 Linux companion, high-speed bulk UVC webcam");
MODULE_LICENSE("GPL");
