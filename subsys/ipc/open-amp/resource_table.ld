/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/linker/devicetree_regions.h>

#define RSC_REGION LINKER_DT_NODE_REGION_NAME_TOKEN(DT_CHOSEN(zephyr_ipc_rsc_table))

SECTION_PROLOGUE(.resource_table,,)
{
	KEEP(*(.resource_table*))
} GROUP_LINK_IN(RSC_REGION)

ASSERT(SIZEOF(.resource_table) > 0 && ADDR(.resource_table) == ORIGIN(RSC_REGION),
       "Check for conflicting resource table placement")
#undef RSC_REGION
