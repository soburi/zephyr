/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/drivers/entropy.h>
#include <zephyr/sys/printk.h>

static int check_entropy(const struct device *dev)
{
	uint8_t buf[256] = {0};

	if (!device_is_ready(dev) || entropy_get_entropy(dev, buf, sizeof(buf)) != 0) {
		printk("RNG failed\n");
		return 1;
	}
	for (size_t i = 0; i < sizeof(buf); i++) {
		if (buf[i] != 0U) {
			return 0;
		}
	}
	return 1;
}

#define ENTROPY_DEVICE(node) DEVICE_DT_GET(node),

int main(void)
{
	const struct device *const devices[] = {
		DT_FOREACH_STATUS_OKAY(virtio_device4, ENTROPY_DEVICE)};

	BUILD_ASSERT(ARRAY_SIZE(devices) > 0U);
	for (size_t i = 0U; i < 16U; i++) {
		ARRAY_FOR_EACH(devices, j) {
			if (check_entropy(devices[j]) != 0) {
				return 1;
			}
		}
	}
	printk("Zephyr remoteproc PASS: 4096 bytes per device (%zu devices)\n",
	       ARRAY_SIZE(devices));
	return 0;
}
