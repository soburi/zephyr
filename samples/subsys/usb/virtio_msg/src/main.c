/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <sample_usbd.h>
#include <zephyr/drivers/vhost/vringh.h>
#include <zephyr/drivers/virtio/virtio_config.h>
#include <zephyr/logging/log.h>
#include <zephyr/random/random.h>
#include <zephyr/usb/usbd.h>

LOG_MODULE_REGISTER(virtio_msg_rng);

BUILD_ASSERT(IS_ENABLED(CONFIG_CSPRNG_ENABLED) && !IS_ENABLED(CONFIG_TEST_CSPRNG_GENERATOR));

#define RNG_NODE DT_NODELABEL(vhost_rng)
#define QUEUE_SIZE DT_PROP(RNG_NODE, queue_size_max)

static void rng_kick(struct vringh *vrh)
{
	struct vhost_iovec reads[1], writes[QUEUE_SIZE];
	struct vringh_iov riov, wiov;
	uint32_t total = 0U;
	uint16_t head;
	int ret;

	vringh_iov_init(&riov, reads, ARRAY_SIZE(reads));
	vringh_iov_init(&wiov, writes, ARRAY_SIZE(writes));
	ret = vringh_getdesc(vrh, &riov, &wiov, &head);
	if (ret != 1) {
		LOG_ERR("Cannot get RNG request (%d)", ret);
		return;
	}

	for (size_t i = 0U; i < wiov.used; i++) {
		ret = sys_csrand_get(wiov.iov[i].iov_base, wiov.iov[i].iov_len);
		if (ret != 0) {
			LOG_ERR("Entropy source failed (%d)", ret);
			ret = vhost_set_device_status(vrh->dev, BIT(DEVICE_STATUS_NEEDS_RESET));
			if (ret != 0) {
				LOG_ERR("Cannot report RNG failure (%d)", ret);
			}
			return;
		}
		total += wiov.iov[i].iov_len;
	}

	ret = vringh_complete(vrh, head, total);
	if (ret != 0) {
		LOG_ERR("Cannot complete RNG request (%d)", ret);
		return;
	}
	vringh_notify(vrh);
}

static void rng_ready(const struct device *dev, uint16_t id, void *arg)
{
	static struct vhost_buf descs[QUEUE_SIZE];
	static struct vringh vrh;
	int ret = vringh_init_device(&vrh, dev, id, descs, ARRAY_SIZE(descs), rng_kick);

	if (ret != 0) {
		LOG_ERR("Cannot initialize RNG queue (%d)", ret);
	}
}

static void vbus_event(struct usbd_context *ctx, const struct usbd_msg *msg)
{
	int ret;

	if (!usbd_can_detect_vbus(ctx)) {
		return;
	}
	if (msg->type == USBD_MSG_VBUS_READY) {
		ret = usbd_enable(ctx);
	} else if (msg->type == USBD_MSG_VBUS_REMOVED) {
		ret = usbd_disable(ctx);
	} else {
		return;
	}
	if (ret != 0) {
		LOG_ERR("USB power transition failed (%d)", ret);
	}
}

int main(void)
{
	const struct device *dev = DEVICE_DT_GET(RNG_NODE);
	struct usbd_context *ctx;
	int ret;

	if (!device_is_ready(dev)) {
		LOG_ERR_DEVICE_NOT_READY(dev);
		return -ENODEV;
	}
	ret = vhost_register_virtq_ready_cb(dev, rng_ready, NULL);
	if (ret != 0) {
		return ret;
	}
	ctx = sample_usbd_init_device(vbus_event);

	if (ctx == NULL) {
		return -ENODEV;
	}
	return usbd_can_detect_vbus(ctx) ? 0 : usbd_enable(ctx);
}
