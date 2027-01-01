/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/drivers/vhost/vringh.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/ztest.h>
#include <resource_table.h>
#include "ipm_dummy.h"

#define NOTIFY_ID 5U
#define RING_ADDR DT_REG_ADDR(DT_NODELABEL(ring_mem))
#define BUF_ADDR  DT_REG_ADDR(DT_NODELABEL(buf_mem))

extern const struct ipm_driver_api ipm_dummy_api;
static struct ipm_dummy_driver_data mailbox;

DEVICE_DT_DEFINE(DT_NODELABEL(test_ipm), NULL, NULL, &mailbox, NULL, POST_KERNEL,
		 CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &ipm_dummy_api);

static K_SEM_DEFINE(ready, 0, 1);
static K_SEM_DEFINE(kicked, 0, 1);
static K_SEM_DEFINE(other_kick, 0, 1);

static void queue_ready(const struct device *dev, uint16_t id, void *arg)
{
	if (id == 0U && arg == &ready) {
		k_sem_give(&ready);
	}
}

static void kick(struct vringh *vrh)
{
	k_sem_give(vrh->dev == DEVICE_DT_GET(DT_NODELABEL(first)) ? &kicked : &other_kick);
}

ZTEST(remoteproc, test_queue)
{
	const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(first));
	const struct device *second = DEVICE_DT_GET(DT_NODELABEL(second));
	const struct device *ipm = DEVICE_DT_GET(DT_NODELABEL(test_ipm));
	volatile struct fw_resource_table *table;
	struct vhost_vring ring;
	struct vringh vrh, other;
	struct vhost_buf other_scratch[4];
	struct vhost_buf scratch[8];
	struct vhost_iovec reads[1], writes[1];
	struct vringh_iov riov, wiov;
	uint16_t head;
	uint64_t features;
	void *raw;
	int length;

	zassert_true(device_is_ready(dev));
	zassert_true(device_is_ready(second));
	rsc_table_get(&raw, &length);
	table = raw;
	zassert_equal(table->hdr.ver, 1U);
	zassert_equal(table->hdr.num, 2U);
	zassert_equal(table->offset[0], offsetof(struct fw_resource_table, vhost_0));
	zassert_equal(table->vhost_0.vdev.type, RSC_VDEV);
	zassert_equal(table->vhost_0.vdev.id, VIRTIO_ID_ENTROPY);
	zassert_equal(table->vhost_0.vdev.dfeatures, 3U);
	zassert_equal(table->vhost_0.vdev.num_of_vrings, 1U);
	zassert_equal(table->vhost_0.vdev.config_len, 2U);
	zassert_equal(table->vhost_0.config[1], 0xcdU);
	zassert_equal(table->vhost_0.vring.da, FW_RSC_U32_ADDR_ANY);
	zassert_equal(table->vhost_0.vring.num, ARRAY_SIZE(scratch));
	zassert_equal(vhost_get_virtq(dev, 0U, &ring), -ENODEV);
	zassert_ok(vhost_register_virtq_ready_cb(dev, queue_ready, &ready));

	zassert_equal(table->offset[1], offsetof(struct fw_resource_table, vhost_1));
	zassert_equal(table->vhost_1.vdev.config_len, 0U);
	zassert_equal(table->vhost_1.vring.num, 4U);
	zassert_ok(vhost_register_virtq_ready_cb(second, queue_ready, &ready));
	memset((void *)DT_REG_ADDR(DT_NODELABEL(second_ring)), 0, 256U);
	table->vhost_1.vring.da = DT_REG_ADDR(DT_NODELABEL(second_ring));
	table->vhost_1.vring.notifyid = NOTIFY_ID + 1U;
	barrier_dmem_fence_full();
	table->vhost_1.vdev.status = VIRTIO_CONFIG_STATUS_DRIVER_OK;
	zassert_ok(k_sem_take(&ready, K_SECONDS(1)));
	zassert_true(vhost_queue_ready(second, 0U));
	zassert_false(vhost_queue_ready(dev, 0U));
	zassert_ok(vringh_init_device(&other, second, 0U, other_scratch, 4U, kick));

	/* Publish the first request before the backend has registered its kick. */
	memset((void *)RING_ADDR, 0, DT_REG_SIZE(DT_NODELABEL(ring_mem)));
	struct virtq_avail *avail = (void *)(RING_ADDR + 0x100U + VIRTQ_AVAIL_RING_OFFSET(8U));

	avail->ring[0] = 2U;
	avail->idx = 1U;
	table->vhost_0.vring.da = 0x4100U;
	table->vhost_0.vring.notifyid = NOTIFY_ID;
	table->vhost_0.vdev.gfeatures = 1U;
	barrier_dmem_fence_full();
	table->vhost_0.vdev.status = VIRTIO_CONFIG_STATUS_DRIVER_OK;

	zassert_ok(k_sem_take(&ready, K_SECONDS(1)));
	zassert_false(vhost_queue_ready(dev, 1U));
	zassert_true(vhost_queue_ready(dev, 0U));
	zassert_ok(vhost_get_driver_features(dev, &features));
	zassert_equal(features, 1U);
	zassert_ok(vhost_get_virtq(dev, 0U, &ring));
	zassert_equal_ptr(ring.desc, (void *)(RING_ADDR + 0x100U));
	zassert_equal_ptr(ring.avail, avail);
	zassert_equal_ptr(ring.used, (void *)(RING_ADDR + 0x1a0U));

	vringh_iov_init(&riov, reads, ARRAY_SIZE(reads));
	vringh_iov_init(&wiov, writes, ARRAY_SIZE(writes));
	zassert_ok(vringh_init_device(&vrh, dev, 0U, scratch, ARRAY_SIZE(scratch), kick));
	zassert_ok(k_sem_take(&kicked, K_SECONDS(1)));

	/* Check address bounds without submitting a permanently invalid chain. */
	struct vhost_buf bad = {.gpa = 0x8ff8U, .len = 16U, .is_write = true};
	size_t nr, nw;

	zassert_equal(vhost_prepare_iovec(dev, 0U, 2U, &bad, 1U, reads, 1U, writes, 1U, &nr, &nw),
		      -EINVAL);
	bad.gpa = 0x100008ff0ULL;
	zassert_equal(vhost_prepare_iovec(dev, 0U, 2U, &bad, 1U, reads, 1U, writes, 1U, &nr, &nw),
		      -EINVAL);
	ring.desc[2] = (struct virtq_desc){
		.addr = 0x8000U, .len = 8U, .flags = VIRTQ_DESC_F_NEXT, .next = 3U};
	ring.desc[3] =
		(struct virtq_desc){.addr = 0x8ff0U, .len = 16U, .flags = VIRTQ_DESC_F_WRITE};
	zassert_equal(vringh_getdesc(&vrh, &riov, &wiov, &head), 1);
	zassert_equal(head, 2U);
	zassert_equal(riov.used, 1U);
	zassert_equal(wiov.used, 1U);
	zassert_equal_ptr(reads[0].iov_base, (void *)BUF_ADDR);
	zassert_equal_ptr(writes[0].iov_base, (void *)(BUF_ADDR + 0xff0U));
	zassert_ok(vringh_complete(&vrh, head, 12U));
	zassert_equal(ring.used->idx, 1U);
	zassert_equal(ring.used->ring[0].id, 2U);
	zassert_equal(ring.used->ring[0].len, 12U);
	zassert_equal(vringh_getdesc(&vrh, &riov, &wiov, &head), 0);

	/* Loopback delivers the outgoing IPM notification as a new kick. */
	ring.avail->flags = VRING_AVAIL_F_NO_INTERRUPT;
	vringh_notify(&vrh);
	zassert_equal(mailbox.regs.id, 0U);
	ring.avail->flags = 0U;
	mailbox.regs.busy = 1U;
	vringh_notify(&vrh);
	k_sleep(K_MSEC(5));
	zassert_true(vhost_queue_ready(dev, 0U));
	mailbox.regs.busy = 0U;
	zassert_ok(k_sem_take(&kicked, K_SECONDS(1)));
	zassert_equal(mailbox.regs.id, NOTIFY_ID);
	zassert_equal(k_sem_take(&other_kick, K_NO_WAIT), -EBUSY);
	zassert_ok(ipm_send(ipm, 0, NOTIFY_ID + 1U, NULL, 0));
	zassert_ok(k_sem_take(&other_kick, K_SECONDS(1)));
	zassert_equal(k_sem_take(&kicked, K_MSEC(20)), -EAGAIN);

	/* Even a rebind at the same address must not reuse the old queue. */
	table->vhost_0.vdev.status = 0U;
	k_sleep(K_MSEC(30));
	table->vhost_0.vdev.status = VIRTIO_CONFIG_STATUS_DRIVER_OK;
	zassert_false(vhost_queue_ready(dev, 0U));
	zassert_ok(ipm_send(ipm, 0, NOTIFY_ID, NULL, 0));
	zassert_equal(k_sem_take(&kicked, K_MSEC(30)), -EAGAIN);
	zassert_true(vhost_queue_ready(second, 0U));
	zassert_true((table->vhost_0.vdev.status & VIRTIO_CONFIG_STATUS_NEEDS_RESET) != 0U);
}

ZTEST_SUITE(remoteproc, NULL, NULL, NULL, NULL, NULL);
