/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT zephyr_vhost_usb

#include <zephyr/drivers/usb/udc.h>
#include <zephyr/drivers/virtio/virtio_config.h>
#include <zephyr/drivers/virtio/virtqueue.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/usb/usbd.h>
#include <string.h>
#include "vhost_msg.h"
#include "vhost_msg_usb.h"

LOG_MODULE_REGISTER(vhost_msg_usb, CONFIG_VHOST_LOG_LEVEL);

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1);
BUILD_ASSERT(DT_INST_PROP(0, device_id) != 0U);
BUILD_ASSERT(DT_INST_PROP(0, queue_size_max) == VMU_QUEUE_SIZE);

struct usb_queue {
	uint8_t __aligned(16) ring[VIRTQ_RING_AREA_SIZE(VMU_QUEUE_SIZE)];
	struct vmu_used *completion;
	uint16_t head;
	uint32_t capacity;
};

struct usb_vhost {
	struct vhost_msg_data msg;
	struct usb_queue queue;
};

static struct usb_queue *get_queue(const struct device *dev)
{
	struct usb_vhost *data = dev->data;

	return &data->queue;
}

static int get_virtq(const struct device *dev, uint16_t id, struct vhost_vring *vr)
{
	uint8_t *ring = get_queue(dev)->ring;

	if (id != 0U || vr == NULL) {
		return -EINVAL;
	}
	if (!vhost_msg_queue_ready(dev, id)) {
		return -ENODEV;
	}

	vr->num = VMU_QUEUE_SIZE;
	vr->desc = (void *)ring;
	vr->avail = (void *)(ring + VIRTQ_AVAIL_RING_OFFSET(VMU_QUEUE_SIZE));
	vr->used = (void *)(ring + VIRTQ_USED_RING_OFFSET(VMU_QUEUE_SIZE));
	return 0;
}

static int prepare_iovec(const struct device *dev, uint16_t id, uint16_t head,
			 const struct vhost_buf *bufs, size_t count,
			 struct vhost_iovec *reads, size_t max_reads,
			 struct vhost_iovec *writes, size_t max_writes,
			 size_t *read_count, size_t *write_count)
{
	struct usb_queue *q = get_queue(dev);

	if (!vhost_msg_queue_ready(dev, id) || q->completion == NULL || head != q->head ||
	    bufs == NULL || count == 0U || writes == NULL || read_count == NULL ||
	    write_count == NULL) {
		return -EINVAL;
	}
	if (count > max_writes) {
		return -E2BIG;
	}

	for (size_t i = 0U; i < count; i++) {
		if (!bufs[i].is_write || bufs[i].gpa >= q->capacity ||
		    bufs[i].len > q->capacity - bufs[i].gpa) {
			return -EINVAL;
		}
		writes[i].iov_base = &q->completion->data[bufs[i].gpa];
		writes[i].iov_len = bufs[i].len;
	}
	*read_count = 0U;
	*write_count = count;
	return 0;
}

static int release_iovec(const struct device *dev, uint16_t id, uint16_t head, uint32_t written)
{
	struct usb_queue *q = get_queue(dev);

	if (id != 0U || head >= VMU_QUEUE_SIZE) {
		return -EINVAL;
	}
	/* The iovecs point directly into the completion record. */
	if (written != 0U && (q->completion == NULL || head != q->head || written > q->capacity)) {
		return -EINVAL;
	}
	return 0;
}

static int send_used(const struct device *dev, const struct virtio_msg_used *event)
{
	struct usb_queue *q = get_queue(dev);
	struct vmu_used *out = q->completion;
	struct vhost_vring vr;
	int ret = get_virtq(dev, 0U, &vr);

	if (ret != 0) {
		return ret;
	}
	if (out == NULL || vr.used->idx != vr.avail->idx || out->event.hdr.id != 0U) {
		return -EINVAL;
	}

	uint16_t idx = sys_le16_to_cpu(vr.used->idx);
	const struct virtq_used_elem *elem = &vr.used->ring[(idx - 1U) % vr.num];
	uint32_t len = sys_le32_to_cpu(elem->len);

	if (sys_le32_to_cpu(elem->id) != q->head || len > q->capacity) {
		return -EINVAL;
	}
	memset(out->data + len, 0, sizeof(out->data) - len);
	out->event = *event;
	out->idx = vr.used->idx;
	out->head = sys_cpu_to_le16(q->head);
	out->len = elem->len;
	return 0;
}

static void reset_queue(const struct device *dev)
{
	struct usb_queue *q = get_queue(dev);

	memset(q, 0, sizeof(*q));
}

static int import_avail(const struct device *dev, const struct virtio_msg_avail *event, size_t size)
{
	const struct vmu_avail *in = CONTAINER_OF(event, struct vmu_avail, event);
	struct usb_queue *q = get_queue(dev);
	struct vhost_vring vr;
	uint16_t head;
	uint16_t id;
	uint32_t seen = 0U;
	uint32_t total = 0U;
	int ret = get_virtq(dev, 0U, &vr);

	if (ret != 0) {
		return ret;
	}
	if (size != sizeof(*in) || q->completion == NULL ||
	    sys_le16_to_cpu(in->idx) != (uint16_t)(sys_le16_to_cpu(vr.avail->idx) + 1U)) {
		return -EINVAL;
	}

	head = sys_le16_to_cpu(in->head);
	id = head;
	/* Replace guest addresses with offsets into the bounded USB IN record. */
	for (;;) {
		if (id >= vr.num || (seen & BIT(id)) != 0U) {
			return -EINVAL;
		}
		seen |= BIT(id);

		const struct vmu_desc *desc = &in->desc[id];
		uint32_t len = sys_le32_to_cpu(desc->len);
		uint16_t flags = sys_le16_to_cpu(desc->flags);

		if ((flags != VMU_WRITE && flags != (VMU_WRITE | VMU_NEXT)) ||
		    len == 0U || len > VMU_DATA_SIZE - total) {
			return -EINVAL;
		}
		vr.desc[id] = (struct virtq_desc){
			.addr = sys_cpu_to_le64(total),
			.len = desc->len,
			.flags = desc->flags,
			.next = desc->next,
		};
		total += len;
		if ((flags & VMU_NEXT) == 0U) {
			break;
		}
		id = sys_le16_to_cpu(desc->next);
	}

	vr.avail->ring[sys_le16_to_cpu(vr.avail->idx) % vr.num] = in->head;
	barrier_dmem_fence_full();
	vr.avail->idx = in->idx;

	q->head = head;
	q->capacity = total;
	return 0;
}

int vhost_msg_usb_submit(const struct device *dev, const struct vmu_avail *in,
			 struct vmu_used *out)
{
	struct usb_queue *q = get_queue(dev);
	int ret;

	if (q->completion != NULL) {
		return -EBUSY;
	}

	/* The kick owns the USB IN record until the backend calls vringh_notify(). */
	memset(out, 0, sizeof(*out));
	q->completion = out;
	ret = vhost_msg_avail(dev, &in->event, sizeof(*in));
	q->completion = NULL;
	if (ret != 0) {
		return ret;
	}
	if (!vhost_msg_queue_ready(dev, 0U) || out->event.hdr.id != VIRTIO_MSG_EVENT_USED) {
		ret = vhost_msg_set_device_status(dev, BIT(DEVICE_STATUS_NEEDS_RESET));
		return ret != 0 ? ret : -EIO;
	}
	return 0;
}

static DEVICE_API(vhost, usb_api) = {
	.prepare_iovec = prepare_iovec,
	.release_iovec = release_iovec,
	.get_virtq = get_virtq,
	.get_driver_features = vhost_msg_get_features,
	.virtq_is_ready = vhost_msg_queue_ready,
	.register_virtq_ready_cb = vhost_msg_register_ready,
	.register_virtq_notify_cb = vhost_msg_register_kick,
	.notify_virtq = vhost_msg_notify_virtq,
	.set_device_status = vhost_msg_set_device_status,
};

static const struct vhost_msg_config msg_config = {
	.device_id = DT_INST_PROP(0, device_id),
	.vendor_id = DT_INST_PROP(0, vendor_id),
	.queue_size = VMU_QUEUE_SIZE,
	.reset = reset_queue,
	.import_avail = import_avail,
	.send_used = send_used,
};

static struct usb_vhost controller;

DEVICE_DT_INST_DEFINE(0, NULL, NULL, &controller, &msg_config, POST_KERNEL,
		      CONFIG_KERNEL_INIT_PRIORITY_DEVICE, &usb_api);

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
	struct virtio_msg_control reply;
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
			err = vhost_msg_usb_submit(usb->dev, &avail, &used);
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
	struct virtio_msg_control req = {0};
	bool was_ready = vhost_queue_ready(usb->dev, 0U);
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
	ret = vhost_msg_control(usb->dev, &req, buf->len, &usb->reply);
	if (ret != 0) {
		return ret;
	}

	if (!vhost_queue_ready(usb->dev, 0U) && usb->active != NULL) {
		uint8_t ep = udc_get_buf_info(usb->active)->ep;

		usb->active = NULL;
		return usbd_ep_dequeue(usbd_class_get_ctx(cls), ep);
	}
	if (!was_ready && vhost_queue_ready(usb->dev, 0U) && usb->active == NULL) {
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
	vhost_msg_reset(usb->dev);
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
