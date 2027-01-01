/*
 * Copyright (c) 2020 STMicroelectronics
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef RESOURCE_TABLE_H__
#define RESOURCE_TABLE_H__

#include <openamp/remoteproc.h>
#include <openamp/virtio.h>

#ifdef __cplusplus
extern "C" {
#endif

#if (CONFIG_OPENAMP_RSC_TABLE_NUM_RPMSG_BUFF > 0)

#define VDEV_ID                 0xFF
#define VRING0_ID               CONFIG_OPENAMP_RSC_TABLE_IPM_RX_ID /* (host to remote) */
#define VRING1_ID               CONFIG_OPENAMP_RSC_TABLE_IPM_TX_ID /* (remote to host) */

#define VRING_COUNT             2
#define RPMSG_IPU_C0_FEATURES   1

#define VRING_RX_ADDRESS        -1  /* allocated by Master processor */
#define VRING_TX_ADDRESS        -1  /* allocated by Master processor */
#define VRING_BUFF_ADDRESS      -1  /* allocated by Master processor */
#define VRING_ALIGNMENT         CONFIG_OPENAMP_VRING_ALIGNMENT

BUILD_ASSERT(VRING_ALIGNMENT > 0, "VRING_ALIGNMENT must be a positive number");
BUILD_ASSERT((VRING_ALIGNMENT & (VRING_ALIGNMENT - 1)) == 0,
	     "VRING_ALIGNMENT must be a power of two");
#endif

#ifdef CONFIG_VHOST_REMOTEPROC
#define VHOST_FOREACH(fn)      DT_FOREACH_STATUS_OKAY(zephyr_vhost_remoteproc, fn)
#define VHOST_INDEX(node)      DT_PROP(node, vdev_index)
#define VHOST_ENTRY(node)      UTIL_CAT(vhost_, VHOST_INDEX(node))
#define VHOST_CONFIG_LEN(node) DT_PROP_LEN_OR(node, config_data, 0)
#define VHOST_ENUM(node)       UTIL_CAT(RSC_TABLE_VDEV_, VHOST_INDEX(node)),
#define VHOST_FIELD(node)                                                                          \
	struct {                                                                                   \
		struct fw_rsc_vdev vdev;                                                           \
		struct fw_rsc_vdev_vring vring;                                                    \
		uint8_t config[ROUND_UP(VHOST_CONFIG_LEN(node), 4)];                               \
	} METAL_PACKED_END VHOST_ENTRY(node);
#define VHOST_OFFSET(node)                                                                         \
	[VHOST_INDEX(node)] = offsetof(struct fw_resource_table, VHOST_ENTRY(node)),
#define VHOST_INIT(node)                                                                           \
	.VHOST_ENTRY(node) = {                                                                     \
		.vdev =                                                                            \
			{                                                                          \
				.type = RSC_VDEV,                                                  \
				.id = DT_PROP(node, device_id),                                    \
				.notifyid = RSC_NOTIFY_ID_ANY,                                     \
				.dfeatures = DT_PROP(node, device_features),                       \
				.config_len = VHOST_CONFIG_LEN(node),                              \
				.num_of_vrings = 1U,                                               \
			},                                                                         \
		.vring =                                                                           \
			{                                                                          \
				.da = FW_RSC_U32_ADDR_ANY,                                         \
				.align = CONFIG_OPENAMP_VRING_ALIGNMENT,                           \
				.num = DT_PROP(node, queue_size_max),                              \
				.notifyid = RSC_NOTIFY_ID_ANY,                                     \
			},                                                                         \
		.config = DT_PROP_OR(node, config_data, {}),                                       \
	},
#endif

enum rsc_table_entries {
#if (CONFIG_OPENAMP_RSC_TABLE_NUM_RPMSG_BUFF > 0)
	RSC_TABLE_VDEV_ENTRY,
#elif defined(CONFIG_VHOST_REMOTEPROC)
	VHOST_FOREACH(VHOST_ENUM)
#endif
#if defined(CONFIG_RAM_CONSOLE)
	RSC_TABLE_TRACE_ENTRY,
#endif
	RSC_TABLE_NUM_ENTRY
};

/* Linux memcpy()s the table, also to device memory: keep the size a multiple of 8 */
struct fw_resource_table {
	struct resource_table hdr;
	uint32_t offset[RSC_TABLE_NUM_ENTRY];

#if (CONFIG_OPENAMP_RSC_TABLE_NUM_RPMSG_BUFF > 0)
	struct fw_rsc_vdev vdev;
	struct fw_rsc_vdev_vring vring0;
	struct fw_rsc_vdev_vring vring1;
#elif defined(CONFIG_VHOST_REMOTEPROC)
	VHOST_FOREACH(VHOST_FIELD)
#endif

#if defined(CONFIG_RAM_CONSOLE)
	/* rpmsg trace entry */
	struct fw_rsc_trace cm_trace;
#endif
} METAL_PACKED_END __aligned(8);

#if (CONFIG_OPENAMP_RSC_TABLE_NUM_RPMSG_BUFF > 0)
	#define VDEV_OFFSET	offsetof(struct fw_resource_table, vdev),
#elif defined(CONFIG_VHOST_REMOTEPROC)
	#define VDEV_OFFSET VHOST_FOREACH(VHOST_OFFSET)
#else
	#define VDEV_OFFSET
#endif

#if defined(CONFIG_RAM_CONSOLE)
#define CM_TRACE_OFFSET [RSC_TABLE_TRACE_ENTRY] = offsetof(struct fw_resource_table, cm_trace),
#else
	#define CM_TRACE_OFFSET
#endif

#define VDEV_ENTRY_HELPER(x)							\
	.vdev = {RSC_VDEV, VIRTIO_ID_RPMSG, 0, RPMSG_IPU_C0_FEATURES, 0, 0, 0,	\
		VRING_COUNT, {0, 0},},						\
	.vring0 = {VRING_TX_ADDRESS, VRING_ALIGNMENT, x, VRING0_ID, 0},		\
	.vring1 = {VRING_RX_ADDRESS, VRING_ALIGNMENT, x, VRING1_ID, 0},

#if (CONFIG_OPENAMP_RSC_TABLE_NUM_RPMSG_BUFF > 0)
	#define VDEV_ENTRY							\
		VDEV_ENTRY_HELPER(CONFIG_OPENAMP_RSC_TABLE_NUM_RPMSG_BUFF)
#elif defined(CONFIG_VHOST_REMOTEPROC)
	#define VDEV_ENTRY VHOST_FOREACH(VHOST_INIT)
#else
	#define VDEV_ENTRY
#endif

#if defined(CONFIG_RAM_CONSOLE)
	#if defined(CONFIG_RAM_CONSOLE_BUFFER_SECTION)
		/* The console writes there, and the address is a constant on 64-bit too */
		#define CM_TRACE_DA	DT_REG_ADDR(DT_CHOSEN(zephyr_ram_console))
	#else
		#define CM_TRACE_DA	(uint32_t)ram_console_buf
	#endif

	#define CM_TRACE_ENTRY							\
		.cm_trace = {							\
			RSC_TRACE,						\
			CM_TRACE_DA, CONFIG_RAM_CONSOLE_BUFFER_SIZE, 0,		\
			"Zephyr_log",						\
		},
#else
	#define CM_TRACE_ENTRY
#endif

#define RESOURCE_TABLE_INIT			\
{						\
	.hdr = {				\
		.ver = 1,			\
		.num = RSC_TABLE_NUM_ENTRY,	\
	},					\
	.offset = {				\
		VDEV_OFFSET			\
		CM_TRACE_OFFSET			\
	},					\
	VDEV_ENTRY				\
	CM_TRACE_ENTRY				\
}

void rsc_table_get(void **table_ptr, int *length);

#if (CONFIG_OPENAMP_RSC_TABLE_NUM_RPMSG_BUFF > 0)
struct fw_rsc_vdev *rsc_table_to_vdev(void *rsc_table);
struct fw_rsc_vdev_vring *rsc_table_get_vring0(void *rsc_table);
struct fw_rsc_vdev_vring *rsc_table_get_vring1(void *rsc_table);
#endif

#ifdef __cplusplus
}
#endif

#endif
