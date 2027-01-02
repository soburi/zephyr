/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only
 */

#ifndef VIRTIO_MSG_USB_WIRE_H_
#define VIRTIO_MSG_USB_WIRE_H_

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif

#define VMU_SUBCLASS 0x56U
#define VMU_PROTOCOL 1U
#define VMU_SEND     1U
#define VMU_RECV     2U

#define VMU_QUEUE_SIZE 8U
#define VMU_DATA_SIZE  128U
#define VMU_NEXT       1U
#define VMU_WRITE      2U

/* Virtio Over Messages revision 1. All multibyte fields are little endian. */
#define VMU_GET_INFO     0x02U
#define VMU_GET_FEATURES 0x03U
#define VMU_SET_FEATURES 0x04U
#define VMU_GET_STATUS   0x07U
#define VMU_SET_STATUS   0x08U
#define VMU_GET_QUEUE    0x09U
#define VMU_SET_QUEUE    0x0aU
#define VMU_GET_SHM      0x0cU
#define VMU_EVENT_AVAIL  0x41U
#define VMU_EVENT_USED   0x42U

struct vmu_header {
	uint8_t type;
	uint8_t id;
	uint16_t dev_num;
	uint16_t token;
	uint16_t size;
};

struct vmu_control {
	struct vmu_header hdr;
	uint32_t words[11];
};

/* USB mirror records follow each event, outside hdr.size. No host addresses. */
struct vmu_desc {
	uint32_t len;
	uint16_t flags;
	uint16_t next;
};

struct vmu_avail {
	struct vmu_header hdr;
	uint32_t queue;
	uint32_t next_offset;
	uint16_t idx;
	uint16_t head;
	struct vmu_desc desc[VMU_QUEUE_SIZE];
};

struct vmu_used {
	struct vmu_header hdr;
	uint32_t queue;
	uint16_t idx;
	uint16_t head;
	uint32_t len;
	uint8_t data[VMU_DATA_SIZE];
};

#define VMU_AVAIL_SIZE 16U
#define VMU_USED_SIZE  12U

#endif /* VIRTIO_MSG_USB_WIRE_H_ */
