/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only
 */

#include <linux/module.h>
#include <linux/usb.h>
#include <linux/virtio.h>
#include <linux/virtio_config.h>
#include <linux/virtio_ring.h>
#include <linux/virtio_ids.h>
#include <xen/xen.h>
#include "virtio_msg_usb.h"

#define VMU_TIMEOUT_MS 3000U

static_assert(sizeof(struct virtio_msg_control) == 52);
static_assert(sizeof(struct virtio_msg_avail) == 16);
static_assert(sizeof(struct virtio_msg_used) == 12);
static_assert(sizeof(struct vmu_avail) == 84);
static_assert(sizeof(struct vmu_used) == 148);

struct vmu {
	struct virtio_device vdev;
	struct usb_interface *intf;
	struct mutex control;
	u16 token;
	u8 status;
	bool disconnected;

	struct virtqueue *vq;
	struct urb *tx;
	struct urb *rx;
	struct vmu_avail *avail;
	struct vmu_used *used;
	struct timer_list timer;
	spinlock_t lock; /* Serializes kicks, completions and shutdown. */
	bool running;
	unsigned int pending;
	u16 sent;
	u32 bytes;
};

static struct vmu *to_vmu(struct virtio_device *vdev)
{
	return container_of(vdev, struct vmu, vdev);
}

/* Only control operations wait for USB. Keep each EP0 OUT/IN pair together. */
static int vmu_xfer(struct vmu *bus, u8 id, struct virtio_msg_control *msg, u16 nreq, u16 nresp)
{
	struct usb_interface *intf = bus->intf;
	struct usb_device *udev = interface_to_usbdev(intf);
	u8 index = intf->cur_altsetting->desc.bInterfaceNumber;
	u16 out = sizeof(msg->hdr) + nreq * sizeof(u32);
	u16 in = sizeof(msg->hdr) + nresp * sizeof(u32);
	int ret = -ENODEV;

	mutex_lock(&bus->control);
	if (bus->disconnected) {
		goto done;
	}
	msg->hdr = (struct virtio_msg_header) {
		.id = id,
		.token = cpu_to_le16(++bus->token),
		.size = cpu_to_le16(out),
	};
	ret = usb_control_msg_send(udev, 0, VMU_SEND, USB_TYPE_VENDOR | USB_RECIP_INTERFACE,
				   0, index, msg, out, VMU_TIMEOUT_MS, GFP_KERNEL);
	if (ret != 0) {
		goto done;
	}
	ret = usb_control_msg_recv(udev, 0, VMU_RECV,
				   USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_INTERFACE,
				   0, index, msg, in, VMU_TIMEOUT_MS, GFP_KERNEL);
	if (ret == 0 && (msg->hdr.type != 1U || msg->hdr.id != id || msg->hdr.dev_num != 0U ||
			 le16_to_cpu(msg->hdr.token) != bus->token ||
			 le16_to_cpu(msg->hdr.size) != in)) {
		ret = -EPROTO;
	}
done:
	mutex_unlock(&bus->control);
	return ret;
}

static u64 vmu_features(struct virtio_device *vdev)
{
	struct virtio_msg_control msg = { .words[1] = cpu_to_le32(2) };

	if (vmu_xfer(to_vmu(vdev), VIRTIO_MSG_GET_FEATURES, &msg, 2, 4) != 0 ||
	    msg.words[0] != 0U || le32_to_cpu(msg.words[1]) != 2U ||
	    le32_to_cpu(msg.words[3]) != 1U || msg.words[2] != 0U) {
		return 0;
	}
	return BIT_ULL(VIRTIO_F_VERSION_1);
}

static int vmu_finalize(struct virtio_device *vdev)
{
	struct virtio_msg_control msg = { .words[1] = cpu_to_le32(2), .words[3] = cpu_to_le32(1) };

	if (vdev->features != BIT_ULL(VIRTIO_F_VERSION_1)) {
		return -EINVAL;
	}
	return vmu_xfer(to_vmu(vdev), VIRTIO_MSG_SET_FEATURES, &msg, 4, 0);
}

static u8 vmu_get_status(struct virtio_device *vdev)
{
	return to_vmu(vdev)->status;
}

static void vmu_set_status(struct virtio_device *vdev, u8 status)
{
	struct vmu *bus = to_vmu(vdev);
	struct virtio_msg_control msg = { .words[0] = cpu_to_le32(status) };
	unsigned long flags;

	if (vmu_xfer(bus, VIRTIO_MSG_SET_STATUS, &msg, 1, 1) != 0 ||
	    le32_to_cpu(msg.words[0]) != status) {
		bus->status = VIRTIO_CONFIG_S_FAILED;
		spin_lock_irqsave(&bus->lock, flags);
		bus->running = false;
		spin_unlock_irqrestore(&bus->lock, flags);
		if ((status & VIRTIO_CONFIG_S_DRIVER_OK) != 0U && !READ_ONCE(bus->disconnected)) {
			usb_queue_reset_device(bus->intf);
		}
		return;
	}

	bus->status = status;
	spin_lock_irqsave(&bus->lock, flags);
	bus->running = !READ_ONCE(bus->disconnected) && status == (VIRTIO_CONFIG_S_ACKNOWLEDGE |
						       VIRTIO_CONFIG_S_DRIVER |
						       VIRTIO_CONFIG_S_FEATURES_OK |
						       VIRTIO_CONFIG_S_DRIVER_OK);
	spin_unlock_irqrestore(&bus->lock, flags);
}

static void vmu_stop(struct vmu *bus)
{
	unsigned long flags;

	spin_lock_irqsave(&bus->lock, flags);
	bus->running = false;
	spin_unlock_irqrestore(&bus->lock, flags);
	timer_delete_sync(&bus->timer);
	usb_kill_urb(bus->tx);
	usb_kill_urb(bus->rx);
	bus->pending = 0;
	bus->sent = 0;
}

static void vmu_reset(struct virtio_device *vdev)
{
	struct vmu *bus = to_vmu(vdev);

	vmu_stop(bus);
	if (!READ_ONCE(bus->disconnected)) {
		vmu_set_status(vdev, 0);
	} else {
		bus->status = 0;
	}
}

static void vmu_fail(struct vmu *bus)
{
	bus->running = false;
	dev_err(&bus->intf->dev, "Queue transfer failed, resetting USB device\n");
	usb_queue_reset_device(bus->intf);
}

static void vmu_timeout(struct timer_list *timer)
{
	struct vmu *bus = timer_container_of(bus, timer, timer);
	unsigned long flags;

	spin_lock_irqsave(&bus->lock, flags);
	if (bus->running && bus->pending != 0U && !timer_pending(timer)) {
		vmu_fail(bus);
	}
	spin_unlock_irqrestore(&bus->lock, flags);
}

/* Snapshot a single chain. The ring holds the backlog while the URBs are busy. */
static bool vmu_pump(struct vmu *bus)
{
	const struct vring *ring = virtqueue_get_vring(bus->vq);
	struct vmu_avail *a = bus->avail;
	u16 id;
	u32 seen = 0;

	if (!bus->running) {
		return false;
	}
	if (bus->pending != 0U || bus->sent == le16_to_cpu(READ_ONCE(ring->avail->idx))) {
		return true;
	}
	virtio_rmb(false);
	memset(a, 0, sizeof(*a));
	a->event.hdr.id = VIRTIO_MSG_EVENT_AVAIL;
	a->event.hdr.size = cpu_to_le16(sizeof(a->event));
	a->head = ring->avail->ring[bus->sent % VMU_QUEUE_SIZE];
	a->idx = cpu_to_le16(++bus->sent);
	id = le16_to_cpu(a->head);
	bus->bytes = 0;
	for (;;) {
		const struct vring_desc *d;
		u32 len;
		u16 flags;

		if (id >= VMU_QUEUE_SIZE || (seen & BIT(id)) != 0U) {
			goto fail;
		}
		seen |= BIT(id);
		d = &ring->desc[id];
		len = le32_to_cpu(d->len);
		flags = le16_to_cpu(d->flags);
		if ((flags != VMU_WRITE && flags != (VMU_WRITE | VMU_NEXT)) ||
		    len == 0U || len > VMU_DATA_SIZE - bus->bytes) {
			goto fail;
		}
		bus->bytes += len;
		a->desc[id].len = d->len;
		a->desc[id].flags = d->flags;
		if ((flags & VMU_NEXT) == 0U) {
			break;
		}
		a->desc[id].next = d->next;
		id = le16_to_cpu(d->next);
	}

	bus->pending = 2;
	if (usb_submit_urb(bus->rx, GFP_ATOMIC) != 0 ||
	    usb_submit_urb(bus->tx, GFP_ATOMIC) != 0) {
		goto fail;
	}
	mod_timer(&bus->timer, jiffies + msecs_to_jiffies(VMU_TIMEOUT_MS));
	return true;
fail:
	vmu_fail(bus);
	return false;
}

static bool vmu_notify(struct virtqueue *vq)
{
	struct vmu *bus = to_vmu(vq->vdev);
	unsigned long flags;
	bool ok;

	spin_lock_irqsave(&bus->lock, flags);
	ok = vmu_pump(bus);
	spin_unlock_irqrestore(&bus->lock, flags);
	return ok;
}

static void vmu_complete(struct urb *request)
{
	struct vmu *bus = request->context;
	struct vmu_used *u = bus->used;
	const struct vring *ring;
	struct vring_used_elem *elem;
	unsigned long flags;
	u16 idx, id;
	u32 offset = 0;
	bool interrupt = false;

	spin_lock_irqsave(&bus->lock, flags);
	if (!bus->running) {
		goto done;
	}
	if (request->status != 0 || request->actual_length != request->transfer_buffer_length) {
		goto fail;
	}
	if (--bus->pending != 0U) {
		goto done;
	}

	timer_delete(&bus->timer);
	ring = virtqueue_get_vring(bus->vq);
	idx = le16_to_cpu(ring->used->idx);
	if (u->event.hdr.id != VIRTIO_MSG_EVENT_USED || u->event.hdr.type != 0U ||
	    u->event.hdr.token != 0U || u->event.hdr.dev_num != 0U ||
	    le16_to_cpu(u->event.hdr.size) != sizeof(u->event) ||
	    u->event.queue != 0U || le16_to_cpu(u->idx) != (u16)(idx + 1U) ||
	    u->head != bus->avail->head || le32_to_cpu(u->len) != bus->bytes) {
		goto fail;
	}

	/* Only the locally published RNG chain determines destinations and lengths. */
	id = le16_to_cpu(bus->avail->head);
	for (;;) {
		const struct vmu_desc *d = &bus->avail->desc[id];
		u32 len = le32_to_cpu(d->len);

		memcpy(phys_to_virt(le64_to_cpu(ring->desc[id].addr)), u->data + offset, len);
		offset += len;
		if ((le16_to_cpu(d->flags) & VMU_NEXT) == 0U) {
			break;
		}
		id = le16_to_cpu(d->next);
	}

	elem = &ring->used->ring[idx % VMU_QUEUE_SIZE];
	elem->id = cpu_to_le32(le16_to_cpu(bus->avail->head));
	elem->len = cpu_to_le32(bus->bytes);
	virtio_wmb(false);
	WRITE_ONCE(ring->used->idx, u->idx);
	virtio_mb(false);
	interrupt = (le16_to_cpu(READ_ONCE(ring->avail->flags)) & VRING_AVAIL_F_NO_INTERRUPT) == 0U;
	vmu_pump(bus);
	goto done;
fail:
	vmu_fail(bus);
done:
	spin_unlock_irqrestore(&bus->lock, flags);
	if (interrupt) {
		vring_interrupt(0, bus->vq);
	}
}

static int vmu_find_vqs(struct virtio_device *vdev, unsigned int nvqs, struct virtqueue *vqs[],
			struct virtqueue_info info[], struct irq_affinity *affinity)
{
	struct vmu *bus = to_vmu(vdev);
	struct virtio_msg_control msg = {0};
	int ret;

	if (nvqs != 1U || info[0].name == NULL || bus->vq != NULL) {
		return -EINVAL;
	}
	ret = vmu_xfer(bus, VIRTIO_MSG_GET_QUEUE, &msg, 1, 10);
	if (ret != 0 || msg.words[0] != 0U || le32_to_cpu(msg.words[1]) != VMU_QUEUE_SIZE ||
	    msg.words[3] != 0U) {
		return ret != 0 ? ret : -EPROTO;
	}

	/* Bus-local identifiers for the descriptor, available and used areas. */
	msg = (struct virtio_msg_control) {
		.words[1] = cpu_to_le32(1),
		.words[2] = cpu_to_le32(VMU_QUEUE_SIZE),
		.words[4] = cpu_to_le32(0x1000),
		.words[6] = cpu_to_le32(0x2000),
		.words[8] = cpu_to_le32(0x3000),
	};
	ret = vmu_xfer(bus, VIRTIO_MSG_SET_QUEUE, &msg, 10, 0);
	if (ret != 0) {
		return ret;
	}
	ret = vmu_xfer(bus, VIRTIO_MSG_GET_QUEUE, &msg, 1, 10);
	if (ret != 0 || msg.words[0] != 0U || le32_to_cpu(msg.words[2]) != VMU_QUEUE_SIZE ||
	    le32_to_cpu(msg.words[3]) != 1U || le32_to_cpu(msg.words[4]) != 0x1000U ||
	    le32_to_cpu(msg.words[6]) != 0x2000U || le32_to_cpu(msg.words[8]) != 0x3000U ||
	    msg.words[5] != 0U || msg.words[7] != 0U || msg.words[9] != 0U) {
		return ret != 0 ? ret : -EPROTO;
	}
	bus->vq = vring_create_virtqueue(0, VMU_QUEUE_SIZE, PAGE_SIZE, vdev, false, false,
					 info[0].ctx, vmu_notify, info[0].callback, info[0].name);
	if (bus->vq == NULL) {
		return -ENOMEM;
	}
	vqs[0] = bus->vq;
	return 0;
}

static void vmu_del_vqs(struct virtio_device *vdev)
{
	struct vmu *bus = to_vmu(vdev);

	vmu_stop(bus);
	if (bus->vq != NULL) {
		vring_del_virtqueue(bus->vq);
		bus->vq = NULL;
	}
}

static const struct virtio_config_ops vmu_ops = {
	.get_features = vmu_features,
	.finalize_features = vmu_finalize,
	.get_status = vmu_get_status,
	.set_status = vmu_set_status,
	.reset = vmu_reset,
	.find_vqs = vmu_find_vqs,
	.del_vqs = vmu_del_vqs,
};

static void vmu_free(struct vmu *bus)
{
	usb_free_urb(bus->tx);
	usb_free_urb(bus->rx);
	kfree(bus->avail);
	kfree(bus->used);
	usb_put_intf(bus->intf);
	kfree(bus);
}

static void vmu_release(struct device *dev)
{
	vmu_free(to_vmu(dev_to_virtio(dev)));
}

static int vmu_probe(struct usb_interface *intf, const struct usb_device_id *id)
{
	struct usb_device *udev = interface_to_usbdev(intf);
	struct usb_endpoint_descriptor *in, *out;
	struct virtio_msg_control msg = {0};
	struct vmu *bus;
	int ret;

	/* virtio-rng uses kmalloc memory and a direct physical split ring here. */
	if (!IS_ENABLED(CONFIG_64BIT) || xen_domain()) {
		return -EOPNOTSUPP;
	}
	ret = usb_find_common_endpoints(intf->cur_altsetting, &in, &out, NULL, NULL);
	if (ret != 0) {
		return ret;
	}

	bus = kzalloc(sizeof(*bus), GFP_KERNEL);
	if (bus == NULL) {
		return -ENOMEM;
	}
	bus->intf = usb_get_intf(intf);
	mutex_init(&bus->control);
	spin_lock_init(&bus->lock);
	timer_setup(&bus->timer, vmu_timeout, 0);
	ret = vmu_xfer(bus, VIRTIO_MSG_GET_INFO, &msg, 0, 11);
	if (ret != 0 || le32_to_cpu(msg.words[0]) != VIRTIO_ID_RNG ||
	    le32_to_cpu(msg.words[6]) != 2U || msg.words[7] != 0U ||
	    le32_to_cpu(msg.words[8]) != 1U) {
		vmu_free(bus);
		return ret != 0 ? ret : -ENODEV;
	}

	bus->tx = usb_alloc_urb(0, GFP_KERNEL);
	bus->rx = usb_alloc_urb(0, GFP_KERNEL);
	bus->avail = kmalloc(sizeof(*bus->avail), GFP_KERNEL);
	bus->used = kmalloc(sizeof(*bus->used), GFP_KERNEL);
	if (bus->tx == NULL || bus->rx == NULL || bus->avail == NULL || bus->used == NULL) {
		vmu_free(bus);
		return -ENOMEM;
	}
	usb_fill_bulk_urb(bus->tx, udev, usb_sndbulkpipe(udev, usb_endpoint_num(out)),
			  bus->avail, sizeof(*bus->avail), vmu_complete, bus);
	usb_fill_bulk_urb(bus->rx, udev, usb_rcvbulkpipe(udev, usb_endpoint_num(in)),
			  bus->used, sizeof(*bus->used), vmu_complete, bus);

	bus->vdev.dev.parent = &intf->dev;
	bus->vdev.dev.release = vmu_release;
	bus->vdev.id.device = VIRTIO_ID_RNG;
	bus->vdev.id.vendor = le32_to_cpu(msg.words[1]);
	bus->vdev.config = &vmu_ops;
	ret = register_virtio_device(&bus->vdev);
	if (ret != 0) {
		put_device(&bus->vdev.dev);
		return ret;
	}
	usb_set_intfdata(intf, bus);
	return 0;
}

static void vmu_disconnect(struct usb_interface *intf)
{
	struct vmu *bus = usb_get_intfdata(intf);

	usb_set_intfdata(intf, NULL);
	mutex_lock(&bus->control);
	WRITE_ONCE(bus->disconnected, true);
	mutex_unlock(&bus->control);
	vmu_stop(bus);
	unregister_virtio_device(&bus->vdev);
}

static const struct usb_device_id vmu_ids[] = {
	{ USB_DEVICE_AND_INTERFACE_INFO(0x2fe3, 0xff01, USB_CLASS_VENDOR_SPEC,
					VMU_SUBCLASS, VMU_PROTOCOL) },
	{}
};
MODULE_DEVICE_TABLE(usb, vmu_ids);

static struct usb_driver vmu_driver = {
	.name = "virtio_msg_usb",
	.id_table = vmu_ids,
	.probe = vmu_probe,
	.disconnect = vmu_disconnect,
};
module_usb_driver(vmu_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Virtio messages over USB RNG prototype");
