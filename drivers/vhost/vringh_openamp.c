/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <openamp/virtio.h>
#include <zephyr/sys/barrier.h>

#include "vhost_remoteproc.h"
#include "vringh_openamp.h"

struct vringh_openamp {
	struct virtio_device vdev;
	struct virtqueue vq;
	uint16_t pending;
	bool notify;
};

static void request_notify(struct virtqueue *vq)
{
	struct vringh_openamp *adapter = vq->priv;

	/* vringh sends the doorbell after releasing its spinlock. */
	adapter->notify = true;
}

#define VHOST_DEV(node) DEVICE_DT_GET(node),

int vringh_openamp_init(struct vringh *vrh)
{
	static const struct device *const devices[] = {
		DT_FOREACH_STATUS_OKAY(zephyr_vhost_remoteproc, VHOST_DEV)};
	static struct vringh_openamp adapters[ARRAY_SIZE(devices)];
	struct vringh_openamp *adapter = NULL;
	struct vring_alloc_info info = {
		.vaddr = vrh->vring.desc,
		.align = CONFIG_OPENAMP_VRING_ALIGNMENT,
		.num_descs = vrh->vring.num,
	};
	int ret;

	for (size_t i = 0U; i < ARRAY_SIZE(devices); i++) {
		if (vrh->dev == devices[i]) {
			adapter = &adapters[i];
			break;
		}
	}
	if (adapter == NULL) {
		return 0;
	}

	adapter->vdev.role = VIRTIO_DEV_DEVICE;
	adapter->pending = UINT16_MAX;
	ret = virtqueue_create(&adapter->vdev, vrh->queue_id, vrh->dev->name, &info, NULL,
			       request_notify, &adapter->vq);
	if (ret != VQUEUE_SUCCESS) {
		return -EINVAL;
	}
	virtqueue_set_shmem_io(&adapter->vq, vhost_remoteproc_buffers(vrh->dev));
	adapter->vq.priv = adapter;
	vrh->openamp = adapter;
	return 0;
}

bool vringh_openamp_get_head(struct vringh_openamp *adapter, uint16_t *head)
{
	struct virtqueue *vq = &adapter->vq;

	if (adapter->pending == UINT16_MAX) {
		uint16_t before = vq->vq_available_idx;
		uint32_t len;

		/* Acquire the published index before OpenAMP reads the ring entry. */
		if (before == vq->vq_ring.avail->idx) {
			return false;
		}
		barrier_dmem_fence_full();

		/*
		 * Only take the head here. The common chain walker validates every
		 * index and maps the full 64-bit addresses through the controller.
		 * Keep the head across mapping failures until vringh commits it.
		 */
		(void)virtqueue_get_first_avail_buffer(vq, &adapter->pending, &len);
		if (before == vq->vq_available_idx) {
			return false;
		}
	}
	*head = adapter->pending;
	return true;
}

void vringh_openamp_commit(struct vringh_openamp *adapter)
{
	adapter->pending = UINT16_MAX;
}

int vringh_openamp_complete(struct vringh_openamp *adapter, uint16_t head, uint32_t len)
{
	return virtqueue_add_consumed_buffer(&adapter->vq, head, len) == VQUEUE_SUCCESS ? 0 : -EIO;
}

bool vringh_openamp_kick(struct vringh_openamp *adapter)
{
	adapter->notify = false;
	virtqueue_kick(&adapter->vq);
	return adapter->notify;
}
