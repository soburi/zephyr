/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only
 */

#ifndef VIRTIO_MSG_WIRE_H_
#define VIRTIO_MSG_WIRE_H_

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif

/* Virtio Over Messages revision 1. All multibyte fields are little endian. */
#define VIRTIO_MSG_GET_INFO     0x02U
#define VIRTIO_MSG_GET_FEATURES 0x03U
#define VIRTIO_MSG_SET_FEATURES 0x04U
#define VIRTIO_MSG_GET_STATUS   0x07U
#define VIRTIO_MSG_SET_STATUS   0x08U
#define VIRTIO_MSG_GET_QUEUE    0x09U
#define VIRTIO_MSG_SET_QUEUE    0x0aU
#define VIRTIO_MSG_GET_SHM      0x0cU
#define VIRTIO_MSG_EVENT_AVAIL  0x41U
#define VIRTIO_MSG_EVENT_USED   0x42U

struct virtio_msg_header {
	uint8_t type;
	uint8_t id;
	uint16_t dev_num;
	uint16_t token;
	uint16_t size;
};

struct virtio_msg_control {
	struct virtio_msg_header hdr;
	uint32_t words[11];
};

struct virtio_msg_avail {
	struct virtio_msg_header hdr;
	uint32_t queue;
	uint32_t next_offset;
};

struct virtio_msg_used {
	struct virtio_msg_header hdr;
	uint32_t queue;
};

#endif /* VIRTIO_MSG_WIRE_H_ */
