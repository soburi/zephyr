/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/init.h>
#include <soc.h>

static int start_remote(void)
{
	wakeup_cpu1();
	return 0;
}

SYS_INIT(start_remote, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
