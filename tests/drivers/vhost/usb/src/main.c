/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/drivers/vhost/vringh.h>
#include <zephyr/drivers/virtio/virtio_config.h>
#include <zephyr/usb/usbd.h>
#include <zephyr/usb/usbh.h>
#include <zephyr/ztest.h>

#include <usbh_ch9.h>
#include <usbh_device.h>
#include "vhost_msg.h"
#include "vhost_msg_usb.h"

static const struct device *const controller = DEVICE_DT_GET(DT_NODELABEL(vhost_test));

static void kick(struct vringh *vrh)
{
	struct vhost_iovec read[1], write[2];
	struct vringh_iov riov, wiov;
	uint16_t head;

	vringh_iov_init(&riov, read, ARRAY_SIZE(read));
	vringh_iov_init(&wiov, write, ARRAY_SIZE(write));
	zassert_equal(vringh_getdesc(vrh, &riov, &wiov, &head), 1);
	zassert_equal(head, 5U);
	zassert_equal(riov.used, 0U);
	zassert_equal(wiov.used, 2U);
	zassert_equal(write[0].iov_len, 24U);
	zassert_equal(write[1].iov_len, 40U);
	memset(write[0].iov_base, 0xa5, write[0].iov_len);
	memset(write[1].iov_base, 0x5a, write[1].iov_len);
	zassert_ok(vringh_complete(vrh, head, 64U));
	vringh_notify(vrh);
}

static void ready(const struct device *dev, uint16_t id, void *arg)
{
	static struct vringh vrh;
	static struct vhost_buf descs[VMU_QUEUE_SIZE];
	uint64_t features;

	zassert_true(vhost_queue_ready(dev, id));
	zassert_ok(vhost_get_driver_features(dev, &features));
	zassert_equal(features, BIT64(VIRTIO_F_VERSION_1));
	zassert_ok(vringh_init_device(&vrh, dev, id, descs, ARRAY_SIZE(descs), kick));
}

static struct virtio_msg_control exchange(struct usb_device *udev, uint8_t id, size_t count,
					  size_t response, struct virtio_msg_control req)
{
	struct virtio_msg_control reply = {0};
	uint16_t len = sizeof(req.hdr) + count * sizeof(uint32_t);
	uint16_t size = sizeof(reply.hdr) + response * sizeof(uint32_t);

	req.hdr.id = id;
	req.hdr.token = sys_cpu_to_le16(42U);
	req.hdr.size = sys_cpu_to_le16(len);
	if (udev == NULL) {
		zassert_ok(vhost_msg_control(controller, &req, len, &reply));
	} else {
		struct net_buf *buf = usbh_xfer_buf_alloc(udev, sizeof(req));

		zassert_not_null(buf);
		net_buf_add_mem(buf, &req, len);
		zassert_ok(usbh_req_setup(udev, 0x41U, VMU_SEND, 0U, 0U, len, buf));
		net_buf_reset(buf);
		zassert_ok(usbh_req_setup(udev, 0xc1U, VMU_RECV, 0U, 0U, size, buf));
		zassert_equal(buf->len, size);
		memcpy(&reply, buf->data, size);
		usbh_xfer_buf_free(udev, buf);
	}
	zassert_equal(reply.hdr.type, 1U);
	zassert_equal(reply.hdr.id, id);
	zassert_equal(reply.hdr.token, req.hdr.token);
	zassert_equal(sys_le16_to_cpu(reply.hdr.size), size);
	return reply;
}

static void status(struct usb_device *udev, uint32_t value, uint32_t expected)
{
	struct virtio_msg_control req = {.words[0] = sys_cpu_to_le32(value)};
	struct virtio_msg_control reply = exchange(udev, VIRTIO_MSG_SET_STATUS, 1U, 1U, req);

	zassert_equal(sys_le32_to_cpu(reply.words[0]), expected);
}

static void negotiate(struct usb_device *udev)
{
	struct virtio_msg_control req = {0};
	struct virtio_msg_control reply;

	reply = exchange(udev, VIRTIO_MSG_GET_INFO, 0U, 11U, req);
	zassert_equal(sys_le32_to_cpu(reply.words[0]), 4U);
	zassert_equal(sys_le32_to_cpu(reply.words[1]), 0x2fe3U);
	status(udev, 0U, 0U);
	status(udev, 1U, 1U);
	status(udev, 3U, 3U);
	req.words[1] = sys_cpu_to_le32(2U);
	reply = exchange(udev, VIRTIO_MSG_GET_FEATURES, 2U, 4U, req);
	zassert_equal(reply.words[2], 0U);
	zassert_equal(sys_le32_to_cpu(reply.words[3]), 1U);
	req.words[3] = reply.words[3];
	req.words[2] = sys_cpu_to_le32(BIT(VIRTIO_RING_F_EVENT_IDX));
	exchange(udev, VIRTIO_MSG_SET_FEATURES, 4U, 0U, req);
	status(udev, 11U, 3U);
	req.words[2] = 0U;
	exchange(udev, VIRTIO_MSG_SET_FEATURES, 4U, 0U, req);
	status(udev, 11U, 11U);
	status(udev, 15U, 11U);
	req.words[1] = sys_cpu_to_le32(1U);
	req.words[2] = sys_cpu_to_le32(VMU_QUEUE_SIZE);
	req.words[3] = 0U;
	exchange(udev, VIRTIO_MSG_SET_QUEUE, 10U, 0U, req);
	reply = exchange(udev, VIRTIO_MSG_GET_QUEUE, 1U, 10U, req);
	zassert_equal(sys_le32_to_cpu(reply.words[3]), 1U);
	status(udev, 15U, 15U);
}

static const struct vmu_avail chain = {
	.event.hdr.id = VIRTIO_MSG_EVENT_AVAIL,
	.event.hdr.size = sys_cpu_to_le16(sizeof(struct virtio_msg_avail)),
	.idx = sys_cpu_to_le16(1U),
	.head = sys_cpu_to_le16(5U),
	.desc[5] = {sys_cpu_to_le32(24U), sys_cpu_to_le16(VMU_WRITE | VMU_NEXT),
		    sys_cpu_to_le16(1U)},
	.desc[1] = {sys_cpu_to_le32(40U), sys_cpu_to_le16(VMU_WRITE), 0U},
};

ZTEST(vhost_usb, test_ring)
{
	struct vmu_avail a = chain;
	struct vmu_used u;

	zassert_ok(vhost_register_virtq_ready_cb(controller, ready, NULL));
	zassert_equal(vhost_msg_usb_submit(controller, &a, &u), -ENODEV);
	negotiate(NULL);
	a.event.hdr.size = sys_cpu_to_le16(sizeof(a));
	zassert_equal(vhost_msg_usb_submit(controller, &a, &u), -EINVAL);
	a = chain;
	a.desc[1].flags = sys_cpu_to_le16(VMU_WRITE | VMU_NEXT);
	a.desc[1].next = a.head;
	zassert_equal(vhost_msg_usb_submit(controller, &a, &u), -EINVAL);
	a.desc[1].flags = 0U;
	zassert_equal(vhost_msg_usb_submit(controller, &a, &u), -EINVAL);
	a.desc[1].flags = sys_cpu_to_le16(VMU_WRITE);
	a.desc[1].len = sys_cpu_to_le32(VMU_DATA_SIZE);
	zassert_equal(vhost_msg_usb_submit(controller, &a, &u), -EINVAL);
	a = chain;
	for (uint32_t i = 1U; i <= 65537U; i++) {
		a.idx = sys_cpu_to_le16((uint16_t)i);
		zassert_ok(vhost_msg_usb_submit(controller, &a, &u));
		zassert_equal(u.idx, a.idx);
		zassert_equal(u.head, a.head);
	}
	zassert_equal(vhost_msg_usb_submit(controller, &a, &u), -EINVAL);
	zassert_ok(vhost_set_device_status(controller, BIT(DEVICE_STATUS_NEEDS_RESET)));
	zassert_false(vhost_queue_ready(controller, 0U));
	status(NULL, 0U, 0U);
}

static int bulk_done(struct usb_device *udev, struct uhc_transfer *xfer)
{
	k_sem_give(xfer->priv);
	return 0;
}

static void bulk(struct usb_device *udev, uint8_t ep, struct net_buf *buf)
{
	struct k_sem done;
	struct uhc_transfer *xfer;

	zassert_ok(k_sem_init(&done, 0U, 1U));
	xfer = usbh_xfer_alloc(udev, ep, bulk_done, &done);
	zassert_not_null(xfer);
	zassert_ok(usbh_xfer_buf_add(udev, xfer, buf));
	zassert_ok(usbh_xfer_enqueue(udev, xfer));
	zassert_ok(k_sem_take(&done, K_SECONDS(2)));
	zassert_ok(xfer->err);
	(void)uhc_xfer_unref(xfer);
}

USBD_CONFIGURATION_DEFINE(config, USB_SCD_SELF_POWERED, 50, NULL);
USBD_DESC_LANG_DEFINE(lang);
USBD_DEVICE_DEFINE(gadget, DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0)), 0x2fe3, 0xff01);
USBH_CONTROLLER_DEFINE(host, DEVICE_DT_GET(DT_NODELABEL(zephyr_uhc0)));

static K_SEM_DEFINE(configured, 0, 1);

static void device_event(struct usbd_context *ctx, const struct usbd_msg *msg)
{
	if (msg->type == USBD_MSG_CONFIGURATION && msg->status == 1) {
		k_sem_give(&configured);
	}
}

ZTEST(vhost_usb, test_usb_reset)
{
	struct usb_device *udev;
	struct net_buf *buf;
	struct vmu_used u;

	zassert_ok(vhost_register_virtq_ready_cb(controller, ready, NULL));
	zassert_ok(usbh_init(&host));
	zassert_ok(usbh_enable(&host));
	zassert_ok(uhc_bus_reset(host.dev));
	zassert_ok(uhc_bus_resume(host.dev));
	zassert_ok(uhc_sof_enable(host.dev));
	zassert_ok(usbd_add_descriptor(&gadget, &lang));
	zassert_ok(usbd_add_configuration(&gadget, USBD_SPEED_FS, &config));
	zassert_ok(usbd_register_class(&gadget, "virtio_msg", USBD_SPEED_FS, 1U));
	zassert_ok(usbd_msg_register_cb(&gadget, device_event));
	zassert_ok(usbd_init(&gadget));
	zassert_ok(usbd_enable(&gadget));
	zassert_ok(k_sem_take(&configured, K_SECONDS(2)));
	udev = usbh_device_get_any(&host);
	zassert_not_null(udev);
	zassert_ok(k_mutex_lock(&udev->mutex, K_SECONDS(1)));
	buf = usbh_xfer_buf_alloc(udev, sizeof(u));
	zassert_not_null(buf);
	for (size_t i = 0U; i < 2U; i++) {
		negotiate(udev);
		net_buf_reset(buf);
		net_buf_add_mem(buf, &chain, sizeof(chain));
		bulk(udev, 0x01U, buf);
		net_buf_reset(buf);
		bulk(udev, 0x81U, buf);
		zassert_equal(buf->len, sizeof(u));
		memcpy(&u, buf->data, sizeof(u));
		zassert_equal(u.event.hdr.id, VIRTIO_MSG_EVENT_USED);
		zassert_equal(u.head, chain.head);
		zassert_equal(u.idx, chain.idx);
		zassert_equal(sys_le32_to_cpu(u.len), 64U);
		zassert_equal(u.data[23], 0xa5U);
		zassert_equal(u.data[24], 0x5aU);
		zassert_equal(u.data[64], 0U);
		status(udev, 0U, 0U);
		zassert_false(vhost_queue_ready(controller, 0U));
	}
	usbh_xfer_buf_free(udev, buf);
	zassert_ok(k_mutex_unlock(&udev->mutex));
	zassert_ok(usbd_disable(&gadget));
	zassert_ok(usbd_shutdown(&gadget));
	zassert_ok(usbh_disable(&host));
}

ZTEST_SUITE(vhost_usb, NULL, NULL, NULL, NULL, NULL);
