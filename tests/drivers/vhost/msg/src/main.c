/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/sys/byteorder.h>
#include <zephyr/ztest.h>
#include "vhost_msg.h"

static int send_used(const struct device *dev, const struct virtio_msg_used *event)
{
	zassert_equal(event->hdr.id, VIRTIO_MSG_EVENT_USED);
	zassert_equal(sys_le16_to_cpu(event->hdr.size), sizeof(*event));
	zassert_equal(event->queue, 0U);
	return -EAGAIN;
}

static void kick(const struct device *dev, uint16_t id, void *arg)
{
	uint32_t *kicks = arg;

	(*kicks)++;
	zassert_equal(vhost_msg_notify_virtq(dev, id), -EAGAIN);
}

static uint32_t control(const struct device *dev, uint8_t id, uint8_t count,
			struct virtio_msg_control *req)
{
	struct virtio_msg_control reply;
	size_t len = sizeof(req->hdr) + count * sizeof(uint32_t);

	req->hdr.id = id;
	req->hdr.size = sys_cpu_to_le16(len);
	zassert_ok(vhost_msg_control(dev, req, len, &reply));
	zassert_equal(reply.hdr.id, id);
	return sys_le32_to_cpu(reply.words[0]);
}

static void status(const struct device *dev, uint32_t value)
{
	struct virtio_msg_control req = {.words[0] = sys_cpu_to_le32(value)};

	zassert_equal(control(dev, VIRTIO_MSG_SET_STATUS, 1U, &req), value);
}

/* A transport with bare events and a four-entry queue. */
ZTEST(vhost_msg, test_queue_events)
{
	const struct vhost_msg_config cfg = {
		.device_id = 3U,
		.queue_size = 4U,
		.send_used = send_used,
	};
	struct vhost_msg_data data = {0};
	const struct device dev = {.config = &cfg, .data = &data};
	struct virtio_msg_control req = {0};
	struct virtio_msg_avail event = {
		.hdr.id = VIRTIO_MSG_EVENT_AVAIL,
		.hdr.size = sys_cpu_to_le16(sizeof(event)),
	};
	uint32_t kicks = 0U;

	zassert_equal(control(&dev, VIRTIO_MSG_GET_INFO, 0U, &req), cfg.device_id);
	status(&dev, 1U);
	status(&dev, 3U);
	req.words[1] = sys_cpu_to_le32(2U);
	req.words[3] = sys_cpu_to_le32(1U);
	control(&dev, VIRTIO_MSG_SET_FEATURES, 4U, &req);
	status(&dev, 11U);
	req.words[1] = sys_cpu_to_le32(1U);
	req.words[2] = sys_cpu_to_le32(cfg.queue_size);
	req.words[3] = 0U;
	control(&dev, VIRTIO_MSG_SET_QUEUE, 10U, &req);
	status(&dev, 15U);

	zassert_ok(vhost_msg_register_kick(&dev, 0U, kick, &kicks));
	zassert_equal(vhost_msg_avail(&dev, &event, sizeof(event) - 1U), -EINVAL);
	zassert_equal(vhost_msg_avail(&dev, &event, sizeof(event) + 1U), -EINVAL);
	event.queue = sys_cpu_to_le32(1U);
	zassert_equal(vhost_msg_avail(&dev, &event, sizeof(event)), -EINVAL);
	event.queue = 0U;
	zassert_ok(vhost_msg_avail(&dev, &event, sizeof(event)));
	status(&dev, 0U);
	zassert_equal(vhost_msg_avail(&dev, &event, sizeof(event)), -ENODEV);
	zassert_equal(kicks, 1U);
}

ZTEST_SUITE(vhost_msg, NULL, NULL, NULL, NULL, NULL);
