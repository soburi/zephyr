/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_DRIVERS_VHOST_REMOTEPROC_H_
#define ZEPHYR_DRIVERS_VHOST_REMOTEPROC_H_

#include <zephyr/device.h>

struct metal_io_region;

struct metal_io_region *vhost_remoteproc_buffers(const struct device *dev);

#endif /* ZEPHYR_DRIVERS_VHOST_REMOTEPROC_H_ */
