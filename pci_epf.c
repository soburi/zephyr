/****************************************************************************
 * drivers/pci/pci_epf.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed to the Apache Software Foundation (ASF) under one or more
 * contributor license agreements.  See the NOTICE file distributed with
 * this work for additional information regarding copyright ownership.  The
 * ASF licenses this file to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance with the
 * License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
 * WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.  See the
 * License for the specific language governing permissions and limitations
 * under the License.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <assert.h>
#include <errno.h>
#include <nuttx/debug.h>
#include <string.h>

#include <nuttx/kmalloc.h>
#include <nuttx/lib/math32.h>
#include <nuttx/nuttx.h>
#include <nuttx/pci/pci_epc.h>
#include <nuttx/pci/pci_epf.h>

/****************************************************************************
 * Private Data
 ****************************************************************************/

static DEFINE_PER_CPU_BSS_BMP(dq_queue_t, g_pcie_epf_device_queue);
#define g_pcie_epf_device_queue this_cpu_var_bmp(g_pcie_epf_device_queue)

static DEFINE_PER_CPU_BSS_BMP(dq_queue_t, g_pcie_epf_driver_queue);
#define g_pcie_epf_driver_queue this_cpu_var_bmp(g_pcie_epf_driver_queue)

static DEFINE_PER_CPU_BMP(mutex_t, g_pcie_epf_lock) = NXMUTEX_INITIALIZER;
#define g_pcie_epf_lock this_cpu_var_bmp(g_pcie_epf_lock)

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/****************************************************************************
 * Name: pcie_epf_match_id
 ****************************************************************************/

static const struct pcie_epf_device_id_s *pcie_epf_match_id(const struct pcie_epf_device_s *dev,
							  const struct pcie_epf_device_id_s *id)
{
	while (id->name[0]) {
		if (strcmp(dev->name, id->name) == 0) {
			return id;
		}

		id++;
	}

	return NULL;
}

/****************************************************************************
 * Name: pcie_epf_match_device
 ****************************************************************************/

static const struct pcie_epf_device_id_s *pcie_epf_match_device(struct pcie_epf_device_s *dev,
							      struct pcie_epf_driver_s *drv)
{
	if (drv->id_table) {
		return pcie_epf_match_id(dev, drv->id_table);
	} else {
		return NULL;
	}
}

/****************************************************************************
 * Name: pcie_epf_unbind
 *
 * Description:
 *   Notify the function driver that the binding between the EPF device and
 * EPC device has been lost.
 *
 *   Invoke to notify the function driver that the binding between the EPF
 * device and EPC device has been lost.
 *
 * Input Parameters:
 *   epf - The EPF device which has lost the binding with the EPC device
 *
 * Returned Value:
 *   None
 *
 ****************************************************************************/

static void pcie_epf_unbind(struct pcie_epf_device_s *epf)
{
	if (epf->driver == NULL || epf->driver->ops->unbind == NULL) {
		LOG_ERR("Invalid epf parameter, unbind failed!\n");
		return;
	}

	nxmutex_lock(&epf->lock);
	if (epf->is_bound) {
		epf->driver->ops->unbind(epf);
		epf->is_bound = false;
	}

	nxmutex_unlock(&epf->lock);
}

/****************************************************************************
 * Name: pcie_epf_bind
 *
 * Description:
 *   Notify the function driver that the EPF device has been bound to a EPC
 * device.
 *
 *   Invoke to notify the function driver that it has been bound to a EPC
 * device.
 *
 * Input Parameters:
 *   epf - The EPF device which has been bound to the EPC device
 *
 * Returned Value:
 *   Return 0 if success, negative if failed
 *
 ****************************************************************************/

static int pcie_epf_bind(struct pcie_epf_device_s *epf)
{
	int ret;

	if (epf->driver == NULL || epf->driver->ops->bind == NULL) {
		LOG_ERR("Invalid epf parameter, bind failed!\n");
		return -EINVAL;
	}

	nxmutex_lock(&epf->lock);
	ret = epf->driver->ops->bind(epf);
	if (ret >= 0) {
		epf->is_bound = true;
	}

	nxmutex_unlock(&epf->lock);
	return ret;
}

void pcie_epf_free_space(struct pcie_epf_device_s *epf, int barno, void *addr)
{
	struct pcie_epf_bar_s *bar;

	if (addr == NULL || barno >= PCI_STD_NUM_BARS) {
		return;
	}

	bar = epf->bar;

	kmm_free(addr);

	bar[barno].phys_addr = 0;
	bar[barno].addr = NULL;
	bar[barno].size = 0;
	bar[barno].barno = 0;
	bar[barno].flags = 0;
}

void *pcie_epf_alloc_space(struct pcie_epf_device_s *epf, int barno, size_t size, size_t align)
{
	struct pcie_epf_bar_s *bar;
	void *space;
	uintptr_t phys_addr;

	if (epf == NULL || barno >= PCI_STD_NUM_BARS) {
		return NULL;
	}

	if (size < 128) {
		size = 128;
	}

	if (align) {
		size = ALIGN_UP(size, align);
	} else {
		size = roundup_pow_of_two(size);
	}

	bar = epf->bar;

	space = pcie_epc_dma_memalign(epf->epc, align, size);
	if (space == NULL) {
		LOG_ERR("Failed to allocate mem space");
		return NULL;
	}

	phys_addr = up_addrenv_va_to_pa(space);

	bar[barno].phys_addr = phys_addr;
	bar[barno].addr = space;
	bar[barno].size = size;
	bar[barno].barno = barno;
	bar[barno].flags |=
		(size > UINT32_MAX) ? PCI_BASE_ADDRESS_MEM_TYPE_64 : PCI_BASE_ADDRESS_MEM_TYPE_32;

	return space;
}
