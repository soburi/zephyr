/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT zephyr_vhost_remoteproc

#include <zephyr/drivers/ipm.h>
#include <zephyr/drivers/vhost.h>
#include <zephyr/drivers/virtio/virtqueue.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/barrier.h>
#include <resource_table.h>
#include <openamp/remoteproc_virtio.h>

#include "vhost_remoteproc.h"

LOG_MODULE_REGISTER(vhost_remoteproc, CONFIG_VHOST_LOG_LEVEL);

#define CONTROLLER   DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_remoteproc)
#define BUF_NODE     DT_PHANDLE(CONTROLLER, buffer_region)
#define BUF_DMA      DT_PROP_OR(CONTROLLER, buffer_dma_address, DT_REG_ADDR(BUF_NODE))
#define RING_NODE(n) DT_INST_PHANDLE(n, vring_region)
#define RING_DA(n)   DT_INST_PROP_OR(n, vring_device_address, DT_REG_ADDR(RING_NODE(n)))
#define RING_ALIGN   CONFIG_OPENAMP_VRING_ALIGNMENT

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(zephyr_remoteproc) == 1,
	     "One remoteproc controller owns the firmware resource table");
BUILD_ASSERT(IS_POWER_OF_TWO(RING_ALIGN) && RING_ALIGN >= 16U);
BUILD_ASSERT((uint64_t)BUF_DMA + DT_REG_SIZE(BUF_NODE) <= BIT64(32));
BUILD_ASSERT(sizeof(struct vring_desc) == sizeof(struct virtq_desc));
BUILD_ASSERT(sizeof(struct vring_used_elem) == sizeof(struct virtq_used_elem));

typedef void (*queue_cb_t)(const struct device *dev, uint16_t queue_id, void *arg);

struct queue_callback {
	queue_cb_t fn;
	void *arg;
};

enum queue_state {
	QUEUE_WAITING,
	QUEUE_ONLINE,
	QUEUE_STOPPED,
};

struct remoteproc_config {
	uintptr_t ring_base;
	uint32_t ring_da;
	size_t ring_size;
	uint16_t queue_size;
	uint32_t features;
	size_t offset;
};

struct remoteproc_data {
	const struct device *dev;
	volatile struct fw_rsc_vdev *vdev;
	struct vhost_vring ring;
	uint32_t notifyid;
	uint32_t da;
	struct k_spinlock lock;
	struct queue_callback ready;
	struct queue_callback kick;
	struct k_work_delayable poll;
	struct k_work_delayable retry;
	struct k_work work;
	enum queue_state state;
};

static const struct device *const ipm = DEVICE_DT_GET(DT_PHANDLE(CONTROLLER, ipm));
static struct metal_io_region buffers;
static struct fw_resource_table *resources;

#define VHOST_DEVICE(n) DEVICE_DT_INST_GET(n),
static const struct device *const devices[] = {DT_INST_FOREACH_STATUS_OKAY(VHOST_DEVICE)};

static bool driver_ready(const struct remoteproc_data *data)
{
	const uint8_t mask = VIRTIO_CONFIG_STATUS_DRIVER_OK | VIRTIO_CONFIG_STATUS_FAILED |
			     VIRTIO_CONFIG_STATUS_NEEDS_RESET;

	return (data->vdev->status & mask) == VIRTIO_CONFIG_STATUS_DRIVER_OK;
}

static bool same_ring(const struct remoteproc_data *data)
{
	const struct remoteproc_config *cfg = data->dev->config;
	const volatile struct fw_rsc_vdev_vring *ring = &data->vdev->vring[0];

	return ring->da == data->da && ring->notifyid == data->notifyid &&
	       ring->num == cfg->queue_size && ring->align == RING_ALIGN;
}

static enum queue_state queue_state_get(struct remoteproc_data *data)
{
	enum queue_state state;

	K_SPINLOCK(&data->lock) {
		/* A reset invalidates all cached ring pointers and indices. */
		if (data->state == QUEUE_ONLINE && (!driver_ready(data) || !same_ring(data))) {
			data->state = QUEUE_STOPPED;
			data->kick = (struct queue_callback){0};
		}
		state = data->state;
	}
	return state;
}

static bool queue_ready(const struct device *dev, uint16_t id)
{
	return id == 0U && queue_state_get(dev->data) == QUEUE_ONLINE;
}

static int get_virtq(const struct device *dev, uint16_t id, struct vhost_vring *ring)
{
	struct remoteproc_data *data = dev->data;

	if (ring == NULL || id != 0U) {
		return -EINVAL;
	}
	if (!queue_ready(dev, id)) {
		return -ENODEV;
	}

	*ring = data->ring;
	return 0;
}

static int get_features(const struct device *dev, uint64_t *features)
{
	const struct remoteproc_config *cfg = dev->config;
	struct remoteproc_data *data = dev->data;

	if (features == NULL) {
		return -EINVAL;
	}
	*features = data->vdev->gfeatures & cfg->features;
	return 0;
}

static int send_doorbell(struct remoteproc_data *data)
{
	int ret;

	barrier_dmem_fence_full();
	ret = ipm_send(ipm, 0, data->notifyid, NULL, 0);
	if (ret == -EBUSY) {
		/* One deferred doorbell covers all completions published so far. */
		ret = k_work_schedule(&data->retry, K_MSEC(1));
		return ret < 0 ? ret : 0;
	}
	return ret;
}

static void retry_doorbell(struct k_work *work)
{
	struct remoteproc_data *data =
		CONTAINER_OF(k_work_delayable_from_work(work), struct remoteproc_data, retry);
	int ret;

	if (!same_ring(data) || (!queue_ready(data->dev, 0U) &&
				 (data->vdev->status & VIRTIO_CONFIG_STATUS_NEEDS_RESET) == 0U)) {
		return;
	}
	ret = send_doorbell(data);
	if (ret < 0) {
		LOG_ERR("Doorbell retry failed (%d)", ret);
		data->vdev->status |= VIRTIO_CONFIG_STATUS_NEEDS_RESET;
	}
}

static int notify_virtq(const struct device *dev, uint16_t id)
{
	struct remoteproc_data *data = dev->data;

	if (id != 0U) {
		return -EINVAL;
	}
	if (!queue_ready(dev, id)) {
		return -ENODEV;
	}

	return send_doorbell(data);
}

static int set_status(const struct device *dev, uint32_t status)
{
	struct remoteproc_data *data = dev->data;

	if (status > UINT8_MAX || !queue_ready(dev, 0U)) {
		return -EINVAL;
	}

	data->vdev->status |= (uint8_t)status;
	return send_doorbell(data);
}

static int prepare_iovec(const struct device *dev, uint16_t id, uint16_t head,
			 const struct vhost_buf *bufs, size_t count, struct vhost_iovec *reads,
			 size_t max_reads, struct vhost_iovec *writes, size_t max_writes,
			 size_t *read_count, size_t *write_count)
{
	const struct remoteproc_config *cfg = dev->config;
	size_t nr = 0U;
	size_t nw = 0U;

	if (id != 0U || head >= cfg->queue_size || bufs == NULL || read_count == NULL ||
	    write_count == NULL || (max_reads > 0U && reads == NULL) ||
	    (max_writes > 0U && writes == NULL)) {
		return -EINVAL;
	}

	*read_count = 0U;
	*write_count = 0U;
	if (!queue_ready(dev, id)) {
		return -ENODEV;
	}
	for (size_t i = 0U; i < count; i++) {
		struct vhost_iovec *iov;
		uint64_t offset = bufs[i].gpa - BUF_DMA;

		if (offset >= DT_REG_SIZE(BUF_NODE) ||
		    bufs[i].len > DT_REG_SIZE(BUF_NODE) - offset) {
			return -EINVAL;
		}
		if (bufs[i].is_write) {
			if (nw >= max_writes) {
				return -E2BIG;
			}
			iov = &writes[nw++];
		} else {
			if (nr >= max_reads) {
				return -E2BIG;
			}
			iov = &reads[nr++];
		}
		iov->iov_base = metal_io_virt(&buffers, offset);
		iov->iov_len = bufs[i].len;
	}
	*read_count = nr;
	*write_count = nw;
	return 0;
}

static int release_iovec(const struct device *dev, uint16_t id, uint16_t head, uint32_t written)
{
	const struct remoteproc_config *cfg = dev->config;
	/* Coherent buffers stay mapped for the lifetime of the firmware. */
	return id == 0U && head < cfg->queue_size ? 0 : -EINVAL;
}

static void process_kick(struct k_work *work)
{
	struct remoteproc_data *data = CONTAINER_OF(work, struct remoteproc_data, work);
	struct queue_callback kick;

	K_SPINLOCK(&data->lock) {
		kick = data->kick;
	}
	if (kick.fn != NULL && queue_ready(data->dev, 0U)) {
		kick.fn(data->dev, 0U, kick.arg);
	}
}

static void doorbell(const struct device *port, void *arg, uint32_t id, volatile void *msg)
{
	for (size_t i = 0U; i < ARRAY_SIZE(devices); i++) {
		struct remoteproc_data *data = devices[i]->data;

		if (!device_is_ready(devices[i])) {
			continue;
		}
		bool match;

		K_SPINLOCK(&data->lock) {
			match = data->state == QUEUE_ONLINE &&
				id == DT_PROP_OR(CONTROLLER, ipm_rx_id, data->notifyid);
		}
		if (match) {
			k_work_submit(&data->work);
		}
	}
}

static int register_kick(const struct device *dev, uint16_t id, queue_cb_t fn, void *arg)
{
	struct remoteproc_data *data = dev->data;

	if (!queue_ready(dev, id)) {
		return -ENODEV;
	}
	K_SPINLOCK(&data->lock) {
		data->kick = (struct queue_callback){fn, arg};
	}
	/* A kick can precede DRIVER_OK or callback registration. */
	if (fn != NULL && data->ring.avail->idx != data->ring.used->idx) {
		k_work_submit(&data->work);
	}
	return 0;
}

static int setup_ring(struct remoteproc_data *data)
{
	const struct remoteproc_config *cfg = data->dev->config;
	const volatile struct fw_rsc_vdev_vring *rsc = &data->vdev->vring[0];
	const uint32_t da = rsc->da;
	const uint32_t notifyid = rsc->notifyid;
	const uint64_t offset = (uint64_t)da - cfg->ring_da;
	const size_t size = rproc_virtio_vring_size(cfg->queue_size, RING_ALIGN);
	struct vring ring;

	if (da == FW_RSC_U32_ADDR_ANY || rsc->num != cfg->queue_size || rsc->align != RING_ALIGN ||
	    notifyid == RSC_NOTIFY_ID_ANY || notifyid > ipm_max_id_val_get(ipm) || size == 0U ||
	    offset >= cfg->ring_size || size > cfg->ring_size - offset ||
	    !IS_ALIGNED(da, RING_ALIGN) || !IS_ALIGNED(cfg->ring_base + offset, RING_ALIGN)) {
		return -EINVAL;
	}

	vring_init(&ring, cfg->queue_size, (void *)(cfg->ring_base + (uintptr_t)offset),
		   RING_ALIGN);
	data->ring.num = cfg->queue_size;
	data->ring.desc = (void *)ring.desc;
	data->ring.avail = (void *)ring.avail;
	data->ring.used = (void *)ring.used;
	data->notifyid = notifyid;
	data->da = da;

	return 0;
}

static int controller_init(const struct device *dev)
{
	static const metal_phys_addr_t base = BUF_DMA;
	void *table;
	int length;
	int ret;

	if (!device_is_ready(ipm)) {
		LOG_ERR_DEVICE_NOT_READY(ipm);
		return -ENODEV;
	}
	for (size_t i = 0U; i < ARRAY_SIZE(devices); i++) {
		const struct remoteproc_config *cfg = devices[i]->config;

		for (size_t j = 0U; j < i; j++) {
			const struct remoteproc_config *other = devices[j]->config;

			if (cfg->ring_base < (uint64_t)other->ring_base + other->ring_size &&
			    other->ring_base < (uint64_t)cfg->ring_base + cfg->ring_size) {
				LOG_ERR("Overlapping vrings for %s and %s", devices[i]->name,
					devices[j]->name);
				return -EINVAL;
			}
		}
	}
	rsc_table_get(&table, &length);
	resources = table;
	metal_io_init(&buffers, (void *)DT_REG_ADDR(BUF_NODE), &base, DT_REG_SIZE(BUF_NODE),
		      UINT_MAX, 0U, NULL);
	ipm_register_callback(ipm, doorbell, NULL);
	ret = ipm_set_enabled(ipm, 1);
	if (ret != 0) {
		ipm_register_callback(ipm, NULL, NULL);
	}
	return ret;
}

DEVICE_DT_DEFINE(CONTROLLER, controller_init, NULL, NULL, NULL, POST_KERNEL, 51, NULL);

static void poll_ready(struct k_work *work)
{
	struct remoteproc_data *data =
		CONTAINER_OF(k_work_delayable_from_work(work), struct remoteproc_data, poll);
	struct queue_callback ready;
	int ret;

	/* Linux updates status without sending a doorbell. */
	enum queue_state state = queue_state_get(data);

	if (state == QUEUE_ONLINE) {
		k_work_schedule(&data->poll, K_MSEC(10));
		return;
	}
	if (state == QUEUE_STOPPED) {
		if (driver_ready(data)) {
			LOG_ERR("Queue reset requires a firmware restart");
			data->vdev->status |= VIRTIO_CONFIG_STATUS_NEEDS_RESET;
		} else if ((data->vdev->status & VIRTIO_CONFIG_STATUS_DRIVER_OK) == 0U) {
			k_work_schedule(&data->poll, K_MSEC(10));
		}
		return;
	}
	if ((data->vdev->status &
	     (VIRTIO_CONFIG_STATUS_FAILED | VIRTIO_CONFIG_STATUS_NEEDS_RESET)) != 0U) {
		return;
	}
	if (!driver_ready(data)) {
		k_work_schedule(&data->poll, K_MSEC(10));
		return;
	}
	barrier_dmem_fence_full();
	ret = setup_ring(data);
	if (ret != 0) {
		LOG_ERR("Cannot start remoteproc virtqueue (%d)", ret);
		data->vdev->status |= VIRTIO_CONFIG_STATUS_NEEDS_RESET;
		return;
	}

	K_SPINLOCK(&data->lock) {
		data->state = QUEUE_ONLINE;
		ready = data->ready;
	}
	k_work_schedule(&data->poll, K_MSEC(10));
	if (ready.fn != NULL) {
		ready.fn(data->dev, 0U, ready.arg);
	}
}

static int register_ready(const struct device *dev, queue_cb_t fn, void *arg)
{
	struct remoteproc_data *data = dev->data;
	bool online;

	K_SPINLOCK(&data->lock) {
		data->ready = (struct queue_callback){fn, arg};
		online = data->state == QUEUE_ONLINE;
	}
	if (online && fn != NULL && queue_ready(dev, 0U)) {
		fn(dev, 0U, arg);
	}
	return 0;
}

struct metal_io_region *vhost_remoteproc_buffers(const struct device *dev)
{
	return &buffers;
}

static int vhost_remoteproc_init(const struct device *dev)
{
	const struct remoteproc_config *cfg = dev->config;
	struct remoteproc_data *data = dev->data;

	if (!device_is_ready(DEVICE_DT_GET(CONTROLLER))) {
		return -ENODEV;
	}
	data->dev = dev;
	data->vdev = (void *)((uint8_t *)resources + cfg->offset);
	k_work_init(&data->work, process_kick);
	k_work_init_delayable(&data->retry, retry_doorbell);
	k_work_init_delayable(&data->poll, poll_ready);
	return k_work_schedule(&data->poll, K_NO_WAIT) < 0 ? -EIO : 0;
}

static DEVICE_API(vhost, remoteproc_api) = {
	.prepare_iovec = prepare_iovec,
	.release_iovec = release_iovec,
	.get_virtq = get_virtq,
	.get_driver_features = get_features,
	.virtq_is_ready = queue_ready,
	.register_virtq_ready_cb = register_ready,
	.register_virtq_notify_cb = register_kick,
	.notify_virtq = notify_virtq,
	.set_device_status = set_status,
};

#define VHOST_DEFINE(n)                                                                            \
	BUILD_ASSERT(DT_SAME_NODE(DT_INST_PHANDLE(n, remoteproc), CONTROLLER));                    \
	BUILD_ASSERT(DT_INST_PROP(n, vdev_index) < ARRAY_SIZE(devices));                           \
	BUILD_ASSERT(IS_POWER_OF_TWO(DT_INST_PROP(n, queue_size_max)) &&                           \
		     DT_INST_PROP(n, queue_size_max) <= 32768U);                                   \
	BUILD_ASSERT(DT_INST_PROP(n, device_id) != 0U);                                            \
	BUILD_ASSERT(DT_INST_PROP(n, device_features) <= BIT_MASK(24));                            \
	BUILD_ASSERT((uint64_t)RING_DA(n) + DT_REG_SIZE(RING_NODE(n)) <= BIT64(32));               \
	BUILD_ASSERT((uint64_t)DT_REG_ADDR(RING_NODE(n)) + DT_REG_SIZE(RING_NODE(n)) <=            \
			     DT_REG_ADDR(BUF_NODE) ||                                              \
		     (uint64_t)DT_REG_ADDR(BUF_NODE) + DT_REG_SIZE(BUF_NODE) <=                    \
			     DT_REG_ADDR(RING_NODE(n)));                                           \
	static struct remoteproc_data data_##n;                                                    \
	static const struct remoteproc_config config_##n = {                                       \
		.ring_base = DT_REG_ADDR(RING_NODE(n)),                                            \
		.ring_da = RING_DA(n),                                                             \
		.ring_size = DT_REG_SIZE(RING_NODE(n)),                                            \
		.queue_size = DT_INST_PROP(n, queue_size_max),                                     \
		.features = DT_INST_PROP(n, device_features),                                      \
		.offset = offsetof(struct fw_resource_table, VHOST_ENTRY(DT_DRV_INST(n))),         \
	};                                                                                         \
	DEVICE_DT_INST_DEFINE(n, vhost_remoteproc_init, NULL, &data_##n, &config_##n, POST_KERNEL, \
			      52, &remoteproc_api);

DT_INST_FOREACH_STATUS_OKAY(VHOST_DEFINE)
