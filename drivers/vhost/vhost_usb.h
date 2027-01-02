/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_DRIVERS_VHOST_USB_H_
#define ZEPHYR_DRIVERS_VHOST_USB_H_

#include <zephyr/device.h>
#include "vhost_usb_wire.h"

void vhost_usb_reset(const struct device *dev);
int vhost_usb_control(const struct device *dev, const struct vmu_control *req, size_t len,
		      struct vmu_control *reply);
int vhost_usb_submit(const struct device *dev, const struct vmu_avail *in, struct vmu_used *out);

#endif /* ZEPHYR_DRIVERS_VHOST_USB_H_ */
