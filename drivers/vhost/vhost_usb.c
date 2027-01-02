/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT zephyr_vhost_usb

#include <zephyr/drivers/vhost.h>
#include <zephyr/drivers/virtio/virtio_config.h>
#include <zephyr/drivers/virtio/virtqueue.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>
#include "vhost_usb.h"

#define VMU_ACKNOWLEDGE BIT(DEVICE_STATUS_ACKNOWLEDGE)
#define VMU_DRIVER      (VMU_ACKNOWLEDGE | BIT(DEVICE_STATUS_DRIVER))
#define VMU_FEATURES_OK (VMU_DRIVER | BIT(DEVICE_STATUS_FEATURES_OK))
#define VMU_READY       (VMU_FEATURES_OK | BIT(DEVICE_STATUS_DRIVER_OK))

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1);
BUILD_ASSERT(DT_INST_PROP(0, device_id) != 0U);
BUILD_ASSERT(DT_INST_PROP(0, queue_size_max) == VMU_QUEUE_SIZE);

typedef void (*queue_cb_t)(const struct device *dev, uint16_t queue_id, void *arg);

struct queue_callback {
	queue_cb_t fn;
	void *arg;
};

struct usb_queue {
	uint32_t status;
	bool negotiated;
	bool enabled;
	uint32_t addresses[6];
	struct queue_callback kick;
	uint8_t __aligned(16) ring[VIRTQ_RING_AREA_SIZE(VMU_QUEUE_SIZE)];
	struct vmu_used *completion;
	uint16_t head;
	uint32_t capacity;
};

struct usb_vhost {
	struct queue_callback ready;
	struct usb_queue queue;
};

static struct usb_queue *get_queue(const struct device *dev)
{
	struct usb_vhost *data = dev->data;

	return &data->queue;
}

static bool queue_ready(const struct device *dev, uint16_t id)
{
	return id == 0U && get_queue(dev)->status == VMU_READY;
}

static int get_virtq(const struct device *dev, uint16_t id, struct vhost_vring *vr)
{
	uint8_t *ring = get_queue(dev)->ring;

	if (id != 0U || vr == NULL) {
		return -EINVAL;
	}
	if (!queue_ready(dev, id)) {
		return -ENODEV;
	}

	vr->num = VMU_QUEUE_SIZE;
	vr->desc = (void *)ring;
	vr->avail = (void *)(ring + VIRTQ_AVAIL_RING_OFFSET(VMU_QUEUE_SIZE));
	vr->used = (void *)(ring + VIRTQ_USED_RING_OFFSET(VMU_QUEUE_SIZE));
	return 0;
}

static int get_features(const struct device *dev, uint64_t *features)
{
	if (features == NULL) {
		return -EINVAL;
	}
	*features = get_queue(dev)->negotiated ? BIT64(VIRTIO_F_VERSION_1) : 0U;
	return 0;
}

static int register_ready(const struct device *dev, queue_cb_t fn, void *arg)
{
	struct usb_vhost *data = dev->data;

	data->ready = (struct queue_callback){fn, arg};
	if (fn != NULL && queue_ready(dev, 0U)) {
		fn(dev, 0U, arg);
	}
	return 0;
}

static int register_kick(const struct device *dev, uint16_t id, queue_cb_t fn, void *arg)
{
	if (id != 0U) {
		return -EINVAL;
	}
	if (!queue_ready(dev, id)) {
		return -ENODEV;
	}
	get_queue(dev)->kick = (struct queue_callback){fn, arg};
	return 0;
}

static int prepare_iovec(const struct device *dev, uint16_t id, uint16_t head,
			 const struct vhost_buf *bufs, size_t count,
			 struct vhost_iovec *reads, size_t max_reads,
			 struct vhost_iovec *writes, size_t max_writes,
			 size_t *read_count, size_t *write_count)
{
	struct usb_queue *q = get_queue(dev);

	if (!queue_ready(dev, id) || q->completion == NULL || head != q->head ||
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

static int notify_virtq(const struct device *dev, uint16_t id)
{
	struct usb_queue *q = get_queue(dev);
	struct vmu_used *out = q->completion;
	struct vhost_vring vr;
	int ret = get_virtq(dev, id, &vr);

	if (ret != 0) {
		return ret;
	}
	if (out == NULL || vr.used->idx != vr.avail->idx || out->hdr.id != 0U) {
		return -EINVAL;
	}

	uint16_t idx = sys_le16_to_cpu(vr.used->idx);
	const struct virtq_used_elem *elem = &vr.used->ring[(idx - 1U) % vr.num];
	uint32_t len = sys_le32_to_cpu(elem->len);

	if (sys_le32_to_cpu(elem->id) != q->head || len > q->capacity) {
		return -EINVAL;
	}
	memset(out->data + len, 0, sizeof(out->data) - len);
	out->hdr.id = VMU_EVENT_USED;
	out->hdr.size = sys_cpu_to_le16(VMU_USED_SIZE);
	out->idx = vr.used->idx;
	out->head = sys_cpu_to_le16(q->head);
	out->len = elem->len;
	return 0;
}

static int set_device_status(const struct device *dev, uint32_t status)
{
	if (status != BIT(DEVICE_STATUS_NEEDS_RESET)) {
		return -EINVAL;
	}
	get_queue(dev)->status |= status;
	return 0;
}

static DEVICE_API(vhost, usb_api) = {
	.prepare_iovec = prepare_iovec,
	.release_iovec = release_iovec,
	.get_virtq = get_virtq,
	.get_driver_features = get_features,
	.virtq_is_ready = queue_ready,
	.register_virtq_ready_cb = register_ready,
	.register_virtq_notify_cb = register_kick,
	.notify_virtq = notify_virtq,
	.set_device_status = set_device_status,
};

static struct usb_vhost controller;

DEVICE_DT_INST_DEFINE(0, NULL, NULL, &controller, NULL, POST_KERNEL,
		      CONFIG_KERNEL_INIT_PRIORITY_DEVICE, &usb_api);

void vhost_usb_reset(const struct device *dev)
{
	struct usb_queue *q = get_queue(dev);

	/* The backend remains attached across USB enumeration and driver resets. */
	memset(q, 0, sizeof(*q));
}

static int set_status(const struct device *dev, uint32_t status)
{
	struct usb_vhost *data = dev->data;
	struct usb_queue *q = &data->queue;

	if (status == 0U) {
		vhost_usb_reset(dev);
		return 0;
	}
	if ((status & q->status) != q->status) {
		return -EINVAL;
	}
	if ((status & BIT(DEVICE_STATUS_FAILED)) != 0U ||
	    (q->status == 0U && status == VMU_ACKNOWLEDGE) ||
	    (q->status == VMU_ACKNOWLEDGE && status == VMU_DRIVER) ||
	    (q->status == VMU_DRIVER && q->negotiated && status == VMU_FEATURES_OK)) {
		q->status = status;
	} else if (q->status == VMU_FEATURES_OK && status == VMU_READY && q->enabled) {
		q->status = status;
		if (data->ready.fn != NULL) {
			data->ready.fn(dev, 0U, data->ready.arg);
		}
	}
	return 0;
}

int vhost_usb_control(const struct device *dev, const struct vmu_control *req, size_t len,
		      struct vmu_control *reply)
{
	struct usb_queue *q = get_queue(dev);
	const uint32_t *in = req->words;
	uint32_t *out = reply->words;
	size_t words;
	size_t count = 0U;

	if (len < sizeof(req->hdr) || len > sizeof(*req) || len % 4U != 0U ||
	    req->hdr.type != 0U || req->hdr.dev_num != 0U ||
	    sys_le16_to_cpu(req->hdr.size) != len) {
		return -EINVAL;
	}

	words = (len - sizeof(req->hdr)) / sizeof(uint32_t);
	memset(reply, 0, sizeof(*reply));
	reply->hdr = req->hdr;
	reply->hdr.type = 1U;

	switch (req->hdr.id) {
	case VMU_GET_INFO:
		if (words != 0U) {
			return -EINVAL;
		}
		out[0] = sys_cpu_to_le32(DT_INST_PROP(0, device_id));
		out[1] = sys_cpu_to_le32(DT_INST_PROP(0, vendor_id));
		out[6] = sys_cpu_to_le32(2U);
		out[8] = sys_cpu_to_le32(1U);
		count = 11U;
		break;
	case VMU_GET_FEATURES:
		if (words != 2U || in[0] != 0U || sys_le32_to_cpu(in[1]) != 2U) {
			return -EINVAL;
		}
		out[1] = sys_cpu_to_le32(2U);
		out[3] = sys_cpu_to_le32(1U); /* VIRTIO_F_VERSION_1 */
		count = 4U;
		break;
	case VMU_SET_FEATURES:
		if (words != 4U || q->status != VMU_DRIVER) {
			return -EINVAL;
		}
		q->negotiated = in[0] == 0U && sys_le32_to_cpu(in[1]) == 2U &&
				  in[2] == 0U && sys_le32_to_cpu(in[3]) == 1U;
		break;
	case VMU_GET_STATUS:
	case VMU_SET_STATUS:
		if (req->hdr.id == VMU_SET_STATUS) {
			if (words != 1U || set_status(dev, sys_le32_to_cpu(in[0])) != 0) {
				return -EINVAL;
			}
		} else if (words != 0U) {
			return -EINVAL;
		}
		out[0] = sys_cpu_to_le32(q->status);
		count = 1U;
		break;
	case VMU_GET_QUEUE:
		if (words != 1U) {
			return -EINVAL;
		}
		out[0] = in[0];
		if (in[0] == 0U) {
			out[1] = sys_cpu_to_le32(VMU_QUEUE_SIZE);
			if (q->enabled) {
				out[2] = out[1];
				out[3] = sys_cpu_to_le32(1U);
				memcpy(&out[4], q->addresses, sizeof(q->addresses));
			}
		}
		count = 10U;
		break;
	case VMU_SET_QUEUE:
		if (words != 10U) {
			return -EINVAL;
		}
		if (!q->enabled && q->status == VMU_FEATURES_OK && in[0] == 0U &&
		    sys_le32_to_cpu(in[1]) == 1U &&
		    sys_le32_to_cpu(in[2]) == VMU_QUEUE_SIZE && in[3] == 0U) {
			memcpy(q->addresses, &in[4], sizeof(q->addresses));
			q->enabled = true;
		}
		break;
	case VMU_GET_SHM:
		if (words != 1U) {
			return -EINVAL;
		}
		out[0] = in[0];
		count = 6U;
		break;
	default:
		return -ENOTSUP;
	}

	reply->hdr.size = sys_cpu_to_le16(sizeof(reply->hdr) + count * sizeof(uint32_t));
	return 0;
}

int vhost_usb_submit(const struct device *dev, const struct vmu_avail *in, struct vmu_used *out)
{
	struct usb_queue *q = get_queue(dev);
	struct vhost_vring vr;
	uint16_t head = sys_le16_to_cpu(in->head);
	uint16_t id = head;
	uint32_t seen = 0U;
	uint32_t total = 0U;
	int ret = get_virtq(dev, 0U, &vr);

	if (ret != 0) {
		return ret;
	}
	if (q->kick.fn == NULL || q->completion != NULL) {
		return -EBUSY;
	}
	if (in->hdr.type != 0U || in->hdr.id != VMU_EVENT_AVAIL || in->hdr.dev_num != 0U ||
	    in->hdr.token != 0U || sys_le16_to_cpu(in->hdr.size) != VMU_AVAIL_SIZE ||
	    in->queue != 0U || in->next_offset != 0U ||
	    sys_le16_to_cpu(in->idx) != (uint16_t)(sys_le16_to_cpu(vr.avail->idx) + 1U)) {
		return -EINVAL;
	}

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

	/* One synchronous kick owns the record until the backend calls vringh_notify(). */
	memset(out, 0, sizeof(*out));
	q->head = head;
	q->capacity = total;
	q->completion = out;
	q->kick.fn(dev, 0U, q->kick.arg);
	q->completion = NULL;
	if (!queue_ready(dev, 0U) || out->hdr.id != VMU_EVENT_USED) {
		q->status |= BIT(DEVICE_STATUS_NEEDS_RESET);
		return -EIO;
	}
	return 0;
}
