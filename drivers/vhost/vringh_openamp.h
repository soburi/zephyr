/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZEPHYR_DRIVERS_VHOST_VRINGH_OPENAMP_H_
#define ZEPHYR_DRIVERS_VHOST_VRINGH_OPENAMP_H_

#include <zephyr/drivers/vhost/vringh.h>

struct vringh_openamp;

#ifdef CONFIG_VHOST_VRINGH_OPENAMP
#define VRINGH_OPENAMP(vrh) ((vrh)->openamp)
#else
#define VRINGH_OPENAMP(vrh) NULL
#endif

int vringh_openamp_init(struct vringh *vrh);
bool vringh_openamp_get_head(struct vringh_openamp *adapter, uint16_t *head);
void vringh_openamp_commit(struct vringh_openamp *adapter);
int vringh_openamp_complete(struct vringh_openamp *adapter, uint16_t head, uint32_t len);
bool vringh_openamp_kick(struct vringh_openamp *adapter);

#endif /* ZEPHYR_DRIVERS_VHOST_VRINGH_OPENAMP_H_ */
