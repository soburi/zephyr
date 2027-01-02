/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only
 */

#ifndef VIRTIO_MSG_USB_WIRE_H_
#define VIRTIO_MSG_USB_WIRE_H_

#include "virtio_msg.h"

#define VMU_SUBCLASS 0x56U
#define VMU_PROTOCOL 1U
#define VMU_SEND     1U
#define VMU_RECV     2U

#define VMU_QUEUE_SIZE 8U
#define VMU_DATA_SIZE  128U
#define VMU_NEXT       1U
#define VMU_WRITE      2U

/* USB mirror records follow each event, outside hdr.size. No host addresses. */
struct vmu_desc {
	uint32_t len;
	uint16_t flags;
	uint16_t next;
};

struct vmu_avail {
	struct virtio_msg_avail event;
	uint16_t idx;
	uint16_t head;
	struct vmu_desc desc[VMU_QUEUE_SIZE];
};

struct vmu_used {
	struct virtio_msg_used event;
	uint16_t idx;
	uint16_t head;
	uint32_t len;
	uint8_t data[VMU_DATA_SIZE];
};

#endif /* VIRTIO_MSG_USB_WIRE_H_ */
