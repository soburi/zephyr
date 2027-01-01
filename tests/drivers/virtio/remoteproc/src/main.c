/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/drivers/virtio.h>
#include <zephyr/drivers/virtio/virtio_config.h>
#include <zephyr/ztest.h>
#include <openamp/remoteproc.h>
#include "ipm_dummy.h"

#define TABLE_ADDR  DT_REG_ADDR(DT_NODELABEL(table_mem))
#define RING_ADDR   DT_REG_ADDR(DT_NODELABEL(ring_mem))
#define VDEV_OFFSET 32U

extern const struct ipm_driver_api ipm_dummy_api;
static struct ipm_dummy_driver_data mailbox;

static int preload(const struct device *dev)
{
	struct resource_table *table = (void *)TABLE_ADDR;
	struct fw_rsc_vdev *vdev = (void *)(TABLE_ADDR + VDEV_OFFSET);

	memset(table, 0, DT_REG_SIZE(DT_NODELABEL(table_mem)));
	table->ver = 1U;
	table->num = 3U;
	table->offset[0] = 128U;
	table->offset[1] = VDEV_OFFSET;
	table->offset[2] = 256U;
	*(uint32_t *)(TABLE_ADDR + table->offset[0]) = RSC_TRACE;
	vdev->type = RSC_VDEV;
	vdev->id = 4U;
	vdev->num_of_vrings = 1U;
	vdev->dfeatures = BIT(0);
	vdev->config_len = 1U;
	*(uint8_t *)&vdev->vring[1] = 0xABU;
	vdev->vring[0].num = 8U;
	vdev->vring[0].align = 64U;
	memcpy((void *)(TABLE_ADDR + table->offset[2]), vdev,
	       sizeof(*vdev) + sizeof(vdev->vring[0]) + vdev->config_len);
	return 0;
}

DEVICE_DT_DEFINE(DT_NODELABEL(test_ipm), preload, NULL, &mailbox, NULL, POST_KERNEL,
		 CONFIG_KERNEL_INIT_PRIORITY_DEVICE, &ipm_dummy_api);

static void complete(void *arg, uint32_t len)
{
	uint32_t *received = arg;

	*received = len;
}

ZTEST(remoteproc, test_queue)
{
	const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(first));
	const struct device *second = DEVICE_DT_GET(DT_NODELABEL(second));
	const struct device *ipm = DEVICE_DT_GET(DT_NODELABEL(test_ipm));
	volatile struct fw_rsc_vdev *vdev = (void *)(TABLE_ADDR + VDEV_OFFSET);
	static struct virtq queue, other;
	uint32_t other_received = 0U;
	uint8_t other_payload[4];
	struct virtq_buf other_buf = {.addr = other_payload, .len = sizeof(other_payload)};
	uint32_t received = 0U;
	uint8_t payload[4];
	size_t length;
	const uint8_t *config;
	struct virtq_buf buf = {.addr = payload, .len = sizeof(payload)};

	zassert_true(device_is_ready(dev));
	zassert_true(device_is_ready(second));
	zassert_ok(virtio_commit_feature_bits(second));
	zassert_ok(virtio_init_virtqueues(second, &other, 1U));
	virtio_finalize_init(second);
	zassert_equal(vdev->vring[0].da, 0U);
	zassert_ok(virtq_add_buffer_chain(&other, &other_buf, 1U, 0U, complete, &other_received,
					  K_NO_WAIT));
	other.used->ring[0].id = other.avail->ring[0];
	other.used->ring[0].len = sizeof(other_payload);
	other.used->idx = 1U;
	config = virtio_get_device_specific_config(dev, &length);
	zassert_equal(length, 1U);
	zassert_not_null(config);
	zassert_equal_ptr(virtio_get_device_specific_config(dev, NULL), config);
	zassert_equal(config[0], 0xABU);
	zassert_true(virtio_read_device_feature_bit(dev, 0));
	zassert_equal(virtio_write_driver_feature_bit(dev, 1, true), -ENOTSUP);
	zassert_ok(virtio_write_driver_feature_bit(dev, 0, true));
	zassert_ok(virtio_commit_feature_bits(dev));
	zassert_equal(vdev->gfeatures, BIT(0));

	vdev->vring[0].num = 16U;
	zassert_equal(virtio_init_virtqueues(dev, &queue, 1U), -EINVAL);
	vdev->vring[0].num = 8U;
	vdev->vring[0].align = 4096U;
	zassert_equal(virtio_init_virtqueues(dev, &queue, 1U), -ENOMEM);
	vdev->vring[0].align = 64U;
	zassert_ok(virtio_init_virtqueues(dev, &queue, 1U));
	zassert_equal(virtio_init_virtqueues(dev, &queue, 1U), -EBUSY);
	zassert_equal(vdev->vring[0].da, RING_ADDR);
	zassert_equal(vdev->vring[0].notifyid, 2U);
	zassert_true(IS_ALIGNED(queue.used, 64U));
	virtio_finalize_init(dev);
	zassert_true((vdev->status & BIT(DEVICE_STATUS_DRIVER_OK)) != 0U);

	zassert_ok(virtq_add_buffer_chain(&queue, &buf, 1U, 0U, complete, &received, K_NO_WAIT));
	queue.used->ring[0].id = queue.avail->ring[0];
	queue.used->ring[0].len = sizeof(payload);
	queue.used->idx = 1U;

	/* The looped-back kick must not be treated as a completion. */
	virtio_notify_virtqueue(dev, 0U);
	zassert_equal(mailbox.regs.id, 7U);
	zassert_equal(received, 0U);
	zassert_ok(ipm_send(ipm, 0, 2U, NULL, 0));
	zassert_equal(received, sizeof(payload));
	zassert_equal(other_received, 0U);
	zassert_ok(ipm_send(ipm, 0, 3U, NULL, 0));
	zassert_equal(other_received, sizeof(other_payload));
}

ZTEST_SUITE(remoteproc, NULL, NULL, NULL, NULL, NULL);
