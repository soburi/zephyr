/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_DRIVERS_VHOST_MSG_H_
#define ZEPHYR_DRIVERS_VHOST_MSG_H_

#include <zephyr/drivers/vhost.h>
#include "virtio_msg.h"

/*
 * Bindings provide dev->config and embed vhost_msg_data first in dev->data.
 * Serialize incoming messages and resets for each device.
 */
struct vhost_msg_config {
	uint32_t device_id;
	uint32_t vendor_id;
	uint16_t queue_size;
	void (*reset)(const struct device *dev);
	/* Optional transport extension following EVENT_AVAIL, consumed before the kick. */
	int (*import_avail)(const struct device *dev, const struct virtio_msg_avail *event,
			    size_t len);
	/* Required. Copy the event before returning if transmission is asynchronous. */
	int (*send_used)(const struct device *dev, const struct virtio_msg_used *event);
};

typedef void (*vhost_msg_cb_t)(const struct device *dev, uint16_t queue_id, void *arg);

struct vhost_msg_callback {
	vhost_msg_cb_t fn;
	void *arg;
};

struct vhost_msg_queue {
	uint32_t status;
	bool negotiated;
	bool enabled;
	uint32_t addresses[6];
	struct vhost_msg_callback kick;
};

struct vhost_msg_data {
	struct vhost_msg_callback ready;
	struct vhost_msg_queue queue;
};

void vhost_msg_reset(const struct device *dev);
int vhost_msg_control(const struct device *dev, const struct virtio_msg_control *req, size_t len,
		      struct virtio_msg_control *reply);
int vhost_msg_avail(const struct device *dev, const struct virtio_msg_avail *event, size_t len);

/* Bindings supply the ring and iovec operations in their VHost driver API. */
bool vhost_msg_queue_ready(const struct device *dev, uint16_t id);
int vhost_msg_get_features(const struct device *dev, uint64_t *features);
int vhost_msg_register_ready(const struct device *dev, vhost_msg_cb_t fn, void *arg);
int vhost_msg_register_kick(const struct device *dev, uint16_t id, vhost_msg_cb_t fn, void *arg);
int vhost_msg_notify_virtq(const struct device *dev, uint16_t id);
int vhost_msg_set_device_status(const struct device *dev, uint32_t status);

#endif /* ZEPHYR_DRIVERS_VHOST_MSG_H_ */
