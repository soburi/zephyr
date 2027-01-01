/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT zephyr_virtio_remoteproc

#include <zephyr/drivers/ipm.h>
#include <zephyr/drivers/virtio.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/device_mmio.h>
#include <openamp/remoteproc.h>
#include "virtio_common.h"

LOG_MODULE_REGISTER(virtio_remoteproc, CONFIG_VIRTIO_LOG_LEVEL);

struct rproc_config {
	const struct device *ipm;
	uint32_t tx_id;
	uint32_t rx_id;
	uint32_t device_id;
	uint32_t vdev_index;
	uintptr_t table;
	size_t table_size;
	uintptr_t ring;
	size_t ring_size;
	uint16_t capacity;
	stack_data_t *descriptors;
	struct virtq_receive_callback_entry *callbacks;
};

struct rproc_data {
	volatile struct resource_table *table;
	volatile struct fw_rsc_vdev *vdev;
	struct virtq *queue;
	uint32_t features;
	size_t config_len;
};

#define RPROC_DEVICE(n) DEVICE_DT_INST_GET(n),
static const struct device *const transports[] = {DT_INST_FOREACH_STATUS_OKAY(RPROC_DEVICE)};

static void received(const struct device *ipm, void *arg, uint32_t id, volatile void *msg)
{
	/* A CPU-directed doorbell can signal more than one queue. */
	for (size_t i = 0U; i < ARRAY_SIZE(transports); i++) {
		const struct device *dev = transports[i];
		const struct rproc_config *cfg = dev->config;
		struct rproc_data *data = dev->data;

		if (cfg->ipm == ipm && cfg->rx_id == id && data->queue != NULL) {
			barrier_dmem_fence_full();
			virtio_isr(dev, VIRTIO_QUEUE_INTERRUPT, data->queue, 1U);
		}
	}
}

static void notify(const struct device *dev, uint16_t index)
{
	const struct rproc_config *cfg = dev->config;
	struct rproc_data *data = dev->data;

	if (index == 0U && data->queue != NULL && virtq_notification_needed(data->queue)) {
		int ret = ipm_send(cfg->ipm, 0, cfg->tx_id, NULL, 0);

		if (ret != 0) {
			LOG_ERR("Queue notification failed (%d)", ret);
		}
	}
}

static int commit(const struct device *dev)
{
	struct rproc_data *data = dev->data;

	if (data->vdev == NULL) {
		return -ENODEV;
	}
	data->vdev->gfeatures = data->features;
	return 0;
}

static int setup(const struct device *dev, struct virtq *vq, uint16_t count)
{
	const struct rproc_config *cfg = dev->config;
	struct rproc_data *data = dev->data;
	volatile struct fw_rsc_vdev_vring *ring = &data->vdev->vring[0];
	const uint32_t num = ring->num;
	const uint32_t align = ring->align;
	size_t used_offset;
	size_t used_size;
	mm_reg_t addr;
	int ret;

	if (data->queue != NULL) {
		return -EBUSY;
	}
	if (count != 1U || num == 0U || num > cfg->capacity || !IS_POWER_OF_TWO(num) ||
	    align < 4U || !IS_POWER_OF_TWO(align) || !IS_ALIGNED(cfg->ring, align) ||
	    !IS_ALIGNED(cfg->ring, 16U)) {
		return -EINVAL;
	}

	used_offset = ROUND_UP(VIRTQ_USED_RING_OFFSET(num), align);
	used_size = VIRTQ_RING_AREA_SIZE(num) - VIRTQ_USED_RING_OFFSET(num);
	if (used_offset + used_size > cfg->ring_size) {
		return -ENOMEM;
	}

	device_map(&addr, cfg->ring, cfg->ring_size, K_MEM_CACHE_NONE);
	vq->desc = (void *)addr;
	vq->max_num = num;
	vq->free_desc_buf = cfg->descriptors;
	vq->recv_cbs = cfg->callbacks;
	ret = virtq_create(vq, num);
	if (ret != 0) {
		return ret;
	}
	/* The firmware may require more than the split ring's four-byte alignment. */
	vq->used = (void *)(addr + used_offset);
	memset(vq->used, 0, used_size);
	data->queue = vq;
	ring->da = cfg->ring;
	ring->notifyid = cfg->rx_id;
	return 0;
}

static void ready(const struct device *dev)
{
	struct rproc_data *data = dev->data;

	barrier_dmem_fence_full();
	data->vdev->status |= BIT(DEVICE_STATUS_DRIVER_OK);
}

static void *config(const struct device *dev, size_t *len)
{
	struct rproc_data *data = dev->data;

	if (len != NULL) {
		*len = data->config_len;
	}
	return data->config_len == 0U ? NULL : (void *)&data->vdev->vring[1];
}

static bool feature(const struct device *dev, int bit)
{
	struct rproc_data *data = dev->data;

	return data->vdev != NULL && bit >= 0 && bit < 32 &&
	       (data->vdev->dfeatures & BIT(bit)) != 0U;
}

static int set_feature(const struct device *dev, int bit, bool value)
{
	struct rproc_data *data = dev->data;

	if (bit < 0 || bit >= 32 || (value && !feature(dev, bit))) {
		return -ENOTSUP;
	}
	WRITE_BIT(data->features, bit, value);
	return 0;
}

static DEVICE_API(virtio, api) = {
	.notify_virtqueue = notify,
	.get_device_specific_config = config,
	.read_device_feature_bit = feature,
	.write_driver_feature_bit = set_feature,
	.commit_feature_bits = commit,
	.init_virtqueues = setup,
	.finalize_init = ready,
};

static int attach(const struct device *dev)
{
	const struct rproc_config *cfg = dev->config;
	struct rproc_data *data = dev->data;
	volatile struct resource_table *table = NULL;
	volatile struct fw_rsc_vdev *vdev = NULL;
	const size_t size = sizeof(*vdev) + sizeof(struct fw_rsc_vdev_vring);
	size_t header;
	uint32_t count;
	uint32_t index = 0U;
	bool shared = false;
	mm_reg_t addr;
	int ret;

	if (!device_is_ready(cfg->ipm)) {
		LOG_ERR_DEVICE_NOT_READY(cfg->ipm);
		return -ENODEV;
	}
	if (cfg->table_size < sizeof(*table) || cfg->tx_id > ipm_max_id_val_get(cfg->ipm)) {
		return -EINVAL;
	}
	for (size_t i = 0U; i < ARRAY_SIZE(transports); i++) {
		const struct device *peer = transports[i];
		const struct rproc_config *other = peer->config;

		if (!device_is_ready(peer)) {
			continue;
		}
		if (cfg->ring < (uint64_t)other->ring + other->ring_size &&
		    other->ring < (uint64_t)cfg->ring + cfg->ring_size) {
			LOG_ERR("Overlapping vrings for %s and %s", dev->name, peer->name);
			return -EINVAL;
		}
		if (cfg->table == other->table) {
			const struct rproc_data *peer_data = peer->data;

			if (cfg->vdev_index == other->vdev_index ||
			    cfg->table_size != other->table_size) {
				LOG_ERR("Conflicting resource table assignment");
				return -EINVAL;
			}
			table = peer_data->table;
		}
		if (cfg->ipm == other->ipm) {
			shared = true;
		}
	}
	if (table == NULL) {
		device_map(&addr, cfg->table, cfg->table_size, K_MEM_CACHE_NONE);
		table = (void *)addr;
	}
	count = table->num;
	if (table->ver != 1U || count > (cfg->table_size - sizeof(*table)) / sizeof(uint32_t)) {
		LOG_ERR("Invalid resource table header");
		return -EINVAL;
	}
	header = sizeof(*table) + count * sizeof(uint32_t);
	for (uint32_t i = 0U; i < count; i++) {
		uint32_t offset = table->offset[i];
		volatile struct fw_rsc_vdev *entry;
		size_t len;

		if (offset < header || offset > cfg->table_size - sizeof(uint32_t) ||
		    !IS_ALIGNED(offset, 4U)) {
			LOG_ERR("Invalid resource offset at index %u", i);
			return -EINVAL;
		}
		entry = (void *)((uintptr_t)table + offset);
		if (entry->type != RSC_VDEV) {
			continue;
		}
		if (index != cfg->vdev_index) {
			index++;
			continue;
		}
		if (cfg->table_size - offset < size || entry->id != cfg->device_id ||
		    entry->num_of_vrings != 1U) {
			LOG_ERR("Unsupported virtual device at index %u", i);
			return -EINVAL;
		}
		len = entry->config_len;
		if (len > cfg->table_size - offset - size) {
			LOG_ERR("Invalid virtual device configuration length");
			return -EINVAL;
		}
		data->config_len = len;
		vdev = entry;
		break;
	}
	if (vdev == NULL) {
		LOG_ERR("Missing VDEV index %u", cfg->vdev_index);
		return -ENODEV;
	}
	if (!shared) {
		ipm_register_callback(cfg->ipm, received, NULL);
		ret = ipm_set_enabled(cfg->ipm, 1);
		if (ret != 0) {
			ipm_register_callback(cfg->ipm, NULL, NULL);
			return ret;
		}
	}
	data->table = table;
	data->vdev = vdev;
	vdev->status = BIT(DEVICE_STATUS_ACKNOWLEDGE) | BIT(DEVICE_STATUS_DRIVER);
	return 0;
}

#define TABLE(n)    DT_INST_PHANDLE(n, resource_table)
#define RING(n)     DT_INST_PHANDLE(n, vring_region)
#define CAPACITY(n) DT_INST_PROP(n, queue_size_max)

#define RPROC_DEFINE(n)                                                                            \
	BUILD_ASSERT(CAPACITY(n) > 0 && CAPACITY(n) <= 32768);                                     \
	BUILD_ASSERT(DT_REG_ADDR(RING(n)) <= UINT32_MAX);                                          \
	static struct rproc_data data_##n;                                                         \
	static stack_data_t descriptors_##n[CAPACITY(n)];                                          \
	static struct virtq_receive_callback_entry callbacks_##n[CAPACITY(n)];                     \
	static const struct rproc_config config_##n = {                                            \
		.ipm = DEVICE_DT_GET(DT_INST_PHANDLE(n, ipm)),                                     \
		.tx_id = DT_INST_PROP(n, ipm_tx_id),                                               \
		.rx_id = DT_INST_PROP(n, ipm_rx_id),                                               \
		.vdev_index = DT_INST_PROP(n, vdev_index),                                         \
		.device_id = DT_INST_PROP(n, device_id),                                           \
		.table = DT_REG_ADDR(TABLE(n)),                                                    \
		.table_size = DT_REG_SIZE(TABLE(n)),                                               \
		.ring = DT_REG_ADDR(RING(n)),                                                      \
		.ring_size = DT_REG_SIZE(RING(n)),                                                 \
		.capacity = CAPACITY(n),                                                           \
		.descriptors = descriptors_##n,                                                    \
		.callbacks = callbacks_##n,                                                        \
	};                                                                                         \
	DEVICE_DT_INST_DEFINE(n, attach, NULL, &data_##n, &config_##n, POST_KERNEL,                \
			      CONFIG_VIRTIO_REMOTEPROC_INIT_PRIORITY, &api);

DT_INST_FOREACH_STATUS_OKAY(RPROC_DEFINE)
