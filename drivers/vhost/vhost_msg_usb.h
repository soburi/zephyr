/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_DRIVERS_VHOST_MSG_USB_H_
#define ZEPHYR_DRIVERS_VHOST_MSG_USB_H_

#include <zephyr/device.h>
#include "virtio_msg_usb.h"

int vhost_msg_usb_submit(const struct device *dev, const struct vmu_avail *in,
			 struct vmu_used *out);

#endif /* ZEPHYR_DRIVERS_VHOST_MSG_USB_H_ */
