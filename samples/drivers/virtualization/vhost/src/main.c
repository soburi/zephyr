/*
 * SPDX-FileCopyrightText: Copyright (c) 2025 TOKITA Hiroshi
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(vhost);

void rng_register_backends(void);

int main(void)
{
	rng_register_backends();

	LOG_INF("VHost sample application started, waiting for the VirtIO driver...");
	k_sleep(K_FOREVER);

	return 0;
}
