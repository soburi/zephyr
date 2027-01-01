/*
 * SPDX-FileCopyrightText: Copyright (c) 2025 TOKITA Hiroshi
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/devicetree.h>
#include <zephyr/drivers/vhost.h>
#include <zephyr/drivers/vhost/vringh.h>
#include <zephyr/logging/log.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(vhost_rng);

/* virtio-rng has a single request queue */
#define RNG_REQUESTQ 0

#define NUM_IOVECS 16

struct rng_state {
	struct vringh vrh;
	struct vhost_iovec reads[NUM_IOVECS];
	struct vhost_iovec writes[NUM_IOVECS];
	struct vhost_buf *descs;
	size_t capacity;
};

static void vringh_kick_handler(struct vringh *vrh)
{
	struct rng_state *state = CONTAINER_OF(vrh, struct rng_state, vrh);
	struct vringh_iov riov, wiov;
	uint16_t head;

	vringh_iov_init(&riov, state->reads, ARRAY_SIZE(state->reads));
	vringh_iov_init(&wiov, state->writes, ARRAY_SIZE(state->writes));

	LOG_DBG("%s: queue_id=%u", __func__, vrh->queue_id);

	while (true) {
		int ret = vringh_getdesc(vrh, &riov, &wiov, &head);

		if (ret < 0) {
			LOG_ERR("vringh_getdesc failed: %d", ret);
			return;
		}

		if (ret == 0) {
			return;
		}

		uint32_t total_len = 0;

		/*
		 * sys_rand_get() is not cryptographically secure; a production
		 * virtio-rng backend must use a hardware entropy source.
		 */
		for (unsigned int i = 0; i < wiov.used; i++) {
			sys_rand_get(wiov.iov[i].iov_base, wiov.iov[i].iov_len);
			total_len += (uint32_t)wiov.iov[i].iov_len;
		}

		barrier_dmem_fence_full();

		ret = vringh_complete(vrh, head, total_len);
		if (ret < 0) {
			LOG_ERR("vringh_complete failed: %d", ret);
			return;
		}

		if (vringh_need_notify(vrh) > 0) {
			vringh_notify(vrh);
		}

		vringh_iov_reset(&riov);
		vringh_iov_reset(&wiov);
	}
}

static void rng_queue_ready(const struct device *dev, uint16_t queue_id, void *user_data)
{
	struct rng_state *state = user_data;

	LOG_DBG("%s(dev=%p, queue_id=%u)", __func__, dev, queue_id);

	if (queue_id != RNG_REQUESTQ) {
		return;
	}

	int err = vringh_init_device(&state->vrh, dev, queue_id, state->descs, state->capacity,
				     vringh_kick_handler);

	if (err != 0) {
		LOG_ERR("vringh_init_device failed: %d", err);
	}
}

static void register_backend(const struct device *dev, struct rng_state *state)
{
	int err;

	if (!device_is_ready(dev)) {
		LOG_ERR("VHost device %s not ready", dev->name);
		return;
	}

	err = vhost_register_virtq_ready_cb(dev, rng_queue_ready, state);
	if (err != 0) {
		LOG_ERR("Failed to register ready callback for %s: %d", dev->name, err);
		return;
	}

	LOG_INF("VHost device %s ready", dev->name);
}

#define REGISTER_BACKEND(node)                                                                     \
	do {                                                                                       \
		static struct vhost_buf descs[DT_PROP(node, queue_size_max)];                      \
		static struct rng_state state = {.descs = descs, .capacity = ARRAY_SIZE(descs)};   \
		register_backend(DEVICE_DT_GET(node), &state);                                     \
	} while (false);

void rng_register_backends(void)
{
	if (IS_ENABLED(CONFIG_VHOST_XEN_MMIO)) {
		DT_FOREACH_STATUS_OKAY(xen_vhost_mmio, REGISTER_BACKEND)
	}
	if (IS_ENABLED(CONFIG_VHOST_XEN_PCI)) {
		DT_FOREACH_STATUS_OKAY(xen_vhost_pci, REGISTER_BACKEND)
	}
	if (IS_ENABLED(CONFIG_VHOST_REMOTEPROC)) {
		DT_FOREACH_STATUS_OKAY(zephyr_vhost_remoteproc, REGISTER_BACKEND)
	}
}
