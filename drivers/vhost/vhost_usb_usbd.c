/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT zephyr_vhost_usb

#include <zephyr/drivers/vhost.h>
#include <zephyr/drivers/usb/udc.h>
#include <zephyr/logging/log.h>
#include <zephyr/usb/usbd.h>
#include "vhost_usb.h"

LOG_MODULE_REGISTER(vhost_usb, CONFIG_VHOST_LOG_LEVEL);

BUILD_ASSERT(sizeof(struct vmu_control) == 52U);
BUILD_ASSERT(sizeof(struct vmu_avail) == 84U);
BUILD_ASSERT(sizeof(struct vmu_used) == 148U);

static struct usb_ep_descriptor bulk_out = {
	.bLength = sizeof(struct usb_ep_descriptor),
	.bDescriptorType = USB_DESC_ENDPOINT,
	.bEndpointAddress = 0x01U,
	.bmAttributes = USB_EP_TYPE_BULK,
	.wMaxPacketSize = sys_cpu_to_le16(64U),
};

static struct usb_ep_descriptor bulk_in = {
	.bLength = sizeof(struct usb_ep_descriptor),
	.bDescriptorType = USB_DESC_ENDPOINT,
	.bEndpointAddress = 0x81U,
	.bmAttributes = USB_EP_TYPE_BULK,
	.wMaxPacketSize = sys_cpu_to_le16(64U),
};

static const void *get_desc(struct usbd_class_data *cls, enum usbd_speed speed)
{
	static struct usb_if_descriptor iface = {
		.bLength = sizeof(struct usb_if_descriptor),
		.bDescriptorType = USB_DESC_INTERFACE,
		.bNumEndpoints = 2U,
		.bInterfaceClass = USB_BCC_VENDOR,
		.bInterfaceSubClass = VMU_SUBCLASS,
		.bInterfaceProtocol = VMU_PROTOCOL,
	};
	static const struct usb_desc_header end;
	static const struct usb_desc_header *const desc[] = {
		(struct usb_desc_header *)&iface,
		(struct usb_desc_header *)&bulk_out,
		(struct usb_desc_header *)&bulk_in,
		&end,
	};

	return desc;
}

struct vmu_usb {
	const struct device *dev;
	struct vmu_control reply;
	struct net_buf *active;
};

static int enqueue(struct usbd_class_data *cls, const struct vmu_used *used)
{
	struct vmu_usb *usb = usbd_class_get_private(cls);
	struct net_buf *buf;
	int ret;

	if (used == NULL) {
		buf = usbd_ep_buf_alloc(cls, bulk_out.bEndpointAddress,
					ROUND_UP(sizeof(struct vmu_avail), 64U));
	} else {
		buf = usbd_ep_buf_alloc(cls, bulk_in.bEndpointAddress, sizeof(*used));
	}
	if (buf == NULL) {
		return -ENOMEM;
	}

	if (used != NULL) {
		net_buf_add_mem(buf, used, sizeof(*used));
	}
	usb->active = buf;
	ret = usbd_ep_enqueue(cls, buf);
	if (ret != 0) {
		usb->active = NULL;
		net_buf_unref(buf);
	}
	return ret;
}

static int request(struct usbd_class_data *cls, struct net_buf *buf, int err)
{
	struct vmu_usb *usb = usbd_class_get_private(cls);
	struct vmu_used used = {0};
	bool out = udc_get_buf_info(buf)->ep == bulk_out.bEndpointAddress;

	if (usb->active != buf) {
		net_buf_unref(buf);
		return 0;
	}
	usb->active = NULL;
	if (err == 0 && out) {
		struct vmu_avail avail;

		if (buf->len == sizeof(avail)) {
			memcpy(&avail, buf->data, sizeof(avail));
			err = vhost_usb_submit(usb->dev, &avail, &used);
		} else {
			err = -EMSGSIZE;
		}
	}
	net_buf_unref(buf);
	if (err != 0) {
		LOG_ERR("Queue transfer failed (%d)", err);
		if (out && usbd_ep_set_halt(usbd_class_get_ctx(cls),
					     bulk_in.bEndpointAddress) != 0) {
			LOG_ERR("Cannot halt bulk IN");
		}
		return 0;
	}

	err = enqueue(cls, out ? &used : NULL);
	if (err != 0) {
		LOG_ERR("Cannot queue USB transfer (%d)", err);
	}
	return 0;
}

static int control_out(struct usbd_class_data *cls, const struct usb_setup_packet *setup,
		       const struct net_buf *buf)
{
	struct vmu_usb *usb = usbd_class_get_private(cls);
	struct vmu_control req = {0};
	int ret;

	if (setup->bmRequestType != 0x41U || setup->bRequest != VMU_SEND ||
	    setup->wLength < sizeof(req.hdr) || setup->wLength > sizeof(req)) {
		return -ENOTSUP;
	}
	if (buf == NULL) {
		return 0;
	}
	if (buf->len != setup->wLength) {
		return -EINVAL;
	}

	memcpy(&req, buf->data, buf->len);
	usb->reply.hdr.size = 0U;
	ret = vhost_usb_control(usb->dev, &req, buf->len, &usb->reply);
	if (ret != 0 || req.hdr.id != VMU_SET_STATUS) {
		return ret;
	}

	if (req.words[0] == 0U && usb->active != NULL) {
		uint8_t ep = udc_get_buf_info(usb->active)->ep;

		usb->active = NULL;
		return usbd_ep_dequeue(usbd_class_get_ctx(cls), ep);
	}
	if (vhost_queue_ready(usb->dev, 0U) && usb->active == NULL) {
		return enqueue(cls, NULL);
	}
	return 0;
}

static struct net_buf *control_in(struct usbd_class_data *cls, const struct usb_setup_packet *setup)
{
	struct vmu_usb *usb = usbd_class_get_private(cls);
	uint16_t len = sys_le16_to_cpu(usb->reply.hdr.size);
	struct net_buf *buf;

	if (setup->bmRequestType != 0xc1U || setup->bRequest != VMU_RECV ||
	    len == 0U || setup->wLength != len) {
		return NULL;
	}
	buf = usbd_ep_ctrl_data_in_alloc(usbd_class_get_ctx(cls), len);
	if (buf != NULL) {
		net_buf_add_mem(buf, &usb->reply, len);
		usb->reply.hdr.size = 0U;
	}
	return buf;
}

static void disable(struct usbd_class_data *cls)
{
	struct vmu_usb *usb = usbd_class_get_private(cls);

	usb->active = NULL;
	usb->reply.hdr.size = 0U;
	vhost_usb_reset(usb->dev);
}

static int init(struct usbd_class_data *cls)
{
	struct vmu_usb *usb = usbd_class_get_private(cls);

	if (!device_is_ready(usb->dev)) {
		LOG_ERR_DEVICE_NOT_READY(usb->dev);
		return -ENODEV;
	}
	return 0;
}

static struct vmu_usb state = {.dev = DEVICE_DT_INST_GET(0)};
static const struct usbd_class_api api = {
	.init = init,
	.get_desc = get_desc,
	.control_to_dev = control_out,
	.control_to_host = control_in,
	.request = request,
	.disable = disable,
};

USBD_DEFINE_CLASS(virtio_msg, &api, &state, NULL);
