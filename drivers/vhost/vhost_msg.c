/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/drivers/virtio/virtio_config.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>
#include "vhost_msg.h"

BUILD_ASSERT(sizeof(struct virtio_msg_control) == 52U);
BUILD_ASSERT(sizeof(struct virtio_msg_avail) == 16U);
BUILD_ASSERT(sizeof(struct virtio_msg_used) == 12U);

#define VIRTIO_MSG_ACKNOWLEDGE BIT(DEVICE_STATUS_ACKNOWLEDGE)
#define VIRTIO_MSG_DRIVER      (VIRTIO_MSG_ACKNOWLEDGE | BIT(DEVICE_STATUS_DRIVER))
#define VIRTIO_MSG_FEATURES_OK (VIRTIO_MSG_DRIVER | BIT(DEVICE_STATUS_FEATURES_OK))
#define VIRTIO_MSG_READY       (VIRTIO_MSG_FEATURES_OK | BIT(DEVICE_STATUS_DRIVER_OK))

static struct vhost_msg_queue *get_queue(const struct device *dev)
{
	struct vhost_msg_data *data = dev->data;

	return &data->queue;
}

bool vhost_msg_queue_ready(const struct device *dev, uint16_t id)
{
	return id == 0U && get_queue(dev)->status == VIRTIO_MSG_READY;
}

int vhost_msg_get_features(const struct device *dev, uint64_t *features)
{
	if (features == NULL) {
		return -EINVAL;
	}
	*features = get_queue(dev)->negotiated ? BIT64(VIRTIO_F_VERSION_1) : 0U;
	return 0;
}

int vhost_msg_register_ready(const struct device *dev, vhost_msg_cb_t fn, void *arg)
{
	struct vhost_msg_data *data = dev->data;

	data->ready = (struct vhost_msg_callback){fn, arg};
	if (fn != NULL && vhost_msg_queue_ready(dev, 0U)) {
		fn(dev, 0U, arg);
	}
	return 0;
}

int vhost_msg_register_kick(const struct device *dev, uint16_t id, vhost_msg_cb_t fn, void *arg)
{
	if (id != 0U) {
		return -EINVAL;
	}
	if (!vhost_msg_queue_ready(dev, id)) {
		return -ENODEV;
	}
	get_queue(dev)->kick = (struct vhost_msg_callback){fn, arg};
	return 0;
}

int vhost_msg_avail(const struct device *dev, const struct virtio_msg_avail *event, size_t len)
{
	const struct vhost_msg_config *cfg = dev->config;
	struct vhost_msg_queue *q = get_queue(dev);

	if (len < sizeof(*event) || event->hdr.type != 0U ||
	    event->hdr.id != VIRTIO_MSG_EVENT_AVAIL || event->hdr.dev_num != 0U ||
	    event->hdr.token != 0U || sys_le16_to_cpu(event->hdr.size) != sizeof(*event) ||
	    event->queue != 0U || event->next_offset != 0U) {
		return -EINVAL;
	}
	if (!vhost_msg_queue_ready(dev, 0U)) {
		return -ENODEV;
	}
	if (q->kick.fn == NULL) {
		return -EBUSY;
	}
	if (cfg->import_avail != NULL) {
		int ret = cfg->import_avail(dev, event, len);

		if (ret != 0) {
			return ret;
		}
	} else if (len != sizeof(*event)) {
		return -EINVAL;
	}
	q->kick.fn(dev, 0U, q->kick.arg);
	return 0;
}

int vhost_msg_notify_virtq(const struct device *dev, uint16_t id)
{
	const struct vhost_msg_config *cfg = dev->config;
	const struct virtio_msg_used event = {
		.hdr.id = VIRTIO_MSG_EVENT_USED,
		.hdr.size = sys_cpu_to_le16(sizeof(event)),
		.queue = sys_cpu_to_le32(id),
	};

	if (!vhost_msg_queue_ready(dev, id)) {
		return -ENODEV;
	}
	return cfg->send_used(dev, &event);
}

int vhost_msg_set_device_status(const struct device *dev, uint32_t status)
{
	if (status != BIT(DEVICE_STATUS_NEEDS_RESET)) {
		return -EINVAL;
	}
	get_queue(dev)->status |= status;
	return 0;
}

void vhost_msg_reset(const struct device *dev)
{
	const struct vhost_msg_config *cfg = dev->config;
	struct vhost_msg_queue *q = get_queue(dev);

	if (cfg->reset != NULL) {
		cfg->reset(dev);
	}
	/* Keep the backend attached across transport and driver resets. */
	memset(q, 0, sizeof(*q));
}

static int set_status(const struct device *dev, uint32_t status)
{
	struct vhost_msg_data *data = dev->data;
	struct vhost_msg_queue *q = &data->queue;

	if (status == 0U) {
		vhost_msg_reset(dev);
		return 0;
	}
	if ((status & q->status) != q->status) {
		return -EINVAL;
	}
	if ((status & BIT(DEVICE_STATUS_FAILED)) != 0U ||
	    (q->status == 0U && status == VIRTIO_MSG_ACKNOWLEDGE) ||
	    (q->status == VIRTIO_MSG_ACKNOWLEDGE && status == VIRTIO_MSG_DRIVER) ||
	    (q->status == VIRTIO_MSG_DRIVER && q->negotiated && status == VIRTIO_MSG_FEATURES_OK)) {
		q->status = status;
	} else if (q->status == VIRTIO_MSG_FEATURES_OK && status == VIRTIO_MSG_READY &&
		   q->enabled) {
		q->status = status;
		if (data->ready.fn != NULL) {
			data->ready.fn(dev, 0U, data->ready.arg);
		}
	}
	return 0;
}

int vhost_msg_control(const struct device *dev, const struct virtio_msg_control *req, size_t len,
		      struct virtio_msg_control *reply)
{
	const struct vhost_msg_config *cfg = dev->config;
	struct vhost_msg_queue *q = get_queue(dev);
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
	case VIRTIO_MSG_GET_INFO:
		if (words != 0U) {
			return -EINVAL;
		}
		out[0] = sys_cpu_to_le32(cfg->device_id);
		out[1] = sys_cpu_to_le32(cfg->vendor_id);
		out[6] = sys_cpu_to_le32(2U);
		out[8] = sys_cpu_to_le32(1U);
		count = 11U;
		break;
	case VIRTIO_MSG_GET_FEATURES:
		if (words != 2U || in[0] != 0U || sys_le32_to_cpu(in[1]) != 2U) {
			return -EINVAL;
		}
		out[1] = sys_cpu_to_le32(2U);
		out[3] = sys_cpu_to_le32(1U); /* VIRTIO_F_VERSION_1 */
		count = 4U;
		break;
	case VIRTIO_MSG_SET_FEATURES:
		if (words != 4U || q->status != VIRTIO_MSG_DRIVER) {
			return -EINVAL;
		}
		q->negotiated = in[0] == 0U && sys_le32_to_cpu(in[1]) == 2U &&
				  in[2] == 0U && sys_le32_to_cpu(in[3]) == 1U;
		break;
	case VIRTIO_MSG_GET_STATUS:
	case VIRTIO_MSG_SET_STATUS:
		if (req->hdr.id == VIRTIO_MSG_SET_STATUS) {
			if (words != 1U || set_status(dev, sys_le32_to_cpu(in[0])) != 0) {
				return -EINVAL;
			}
		} else if (words != 0U) {
			return -EINVAL;
		}
		out[0] = sys_cpu_to_le32(q->status);
		count = 1U;
		break;
	case VIRTIO_MSG_GET_QUEUE:
		if (words != 1U) {
			return -EINVAL;
		}
		out[0] = in[0];
		if (in[0] == 0U) {
			out[1] = sys_cpu_to_le32(cfg->queue_size);
			if (q->enabled) {
				out[2] = out[1];
				out[3] = sys_cpu_to_le32(1U);
				memcpy(&out[4], q->addresses, sizeof(q->addresses));
			}
		}
		count = 10U;
		break;
	case VIRTIO_MSG_SET_QUEUE:
		if (words != 10U) {
			return -EINVAL;
		}
		if (!q->enabled && q->status == VIRTIO_MSG_FEATURES_OK && in[0] == 0U &&
		    sys_le32_to_cpu(in[1]) == 1U &&
		    sys_le32_to_cpu(in[2]) == cfg->queue_size && in[3] == 0U) {
			memcpy(q->addresses, &in[4], sizeof(q->addresses));
			q->enabled = true;
		}
		break;
	case VIRTIO_MSG_GET_SHM:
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
