/****************************************************************************
 * drivers/pci/pcie_epc_mem.c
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
#include <strings.h>
#include <sys/param.h>

#include <nuttx/bits.h>
#include <nuttx/kmalloc.h>
#include <nuttx/lib/math32.h>
#include <nuttx/pci/pci_epc.h>

static struct pcie_epc_mem_s *pcie_epc_mem_find(const struct device *dev, uintptr_t phys_addr)
{
	unsigned int i;

	for (i = 0; i < epc->num_windows; i++) {
		if (phys_addr >= epc->mem[i].phys_base &&
		    phys_addr < epc->mem[i].phys_base + epc->mem[i].size) {
			return &epc->mem[i];
		}
	}

	return NULL;
}

int pcie_epc_mem_multi_init(struct pcie_epc_ctrl_s *epc, const struct pcie_epc_mem_window_s *windows,
			   unsigned int num_windows)
{
	unsigned int i;

	if (epc == NULL || windows == NULL) {
		return -EINVAL;
	}

	epc->mem = kmm_calloc(num_windows, sizeof(*epc->mem));
	if (epc->mem == NULL) {
		return -ENOMEM;
	}

	for (i = 0; i < num_windows; i++) {
		size_t pages = windows[i].size / windows[i].page_size;
		size_t bitmap_size = BITS_TO_LONGS(pages) * sizeof(long);

		unsigned long *bitmap = kmm_zalloc(bitmap_size);
		if (bitmap == NULL) {
			goto err;
		}

		epc->mem[i].virt_base = windows[i].virt_base;
		epc->mem[i].phys_base = windows[i].phys_base;
		epc->mem[i].size = windows[i].size;
		epc->mem[i].page_size = windows[i].page_size;
		epc->mem[i].bitmap = bitmap;
		epc->mem[i].pages = pages;
		nxmutex_init(&epc->mem[i].lock);
	}

	epc->num_windows = num_windows;
	return 0;

err:
	while (i-- > 0) {
		nxmutex_destroy(&epc->mem[i].lock);
		kmm_free(epc->mem[i].bitmap);
	}

	kmm_free(epc->mem);
	epc->mem = NULL;

	return -ENOMEM;
}

int pcie_epc_mem_init(const struct device *dev, void *virt, uintptr_t phys, size_t size,
		     size_t page_size)
{
	struct pcie_epc_mem_window_s window;

	window.virt_base = virt;
	window.phys_base = phys;
	window.size = size;
	window.page_size = page_size;

	return pcie_epc_mem_multi_init(epc, &window, 1);
}

void pcie_epc_mem_exit(const struct device *dev)
{
	unsigned int i;

	if (epc->num_windows == 0) {
		return;
	}

	for (i = 0; i < epc->num_windows; i++) {
		nxmutex_destroy(&epc->mem[i].lock);
		kmm_free(epc->mem[i].bitmap);
	}

	kmm_free(epc->mem);
	epc->mem = NULL;
	epc->num_windows = 0;
}

void *pcie_epc_mem_alloc_addr(const struct device *dev, uintptr_t *phys, size_t size)
{
	unsigned int i;

	for (i = 0; i < epc->num_windows; i++) {
		struct pcie_epc_mem_s *mem = &epc->mem[i];
		size_t pages = div_round_up(size, mem->page_size);
		size_t pageno;

		nxmutex_lock(&mem->lock);
		pageno = bitmap_find_free_region(mem->bitmap, mem->pages, pages);
		nxmutex_unlock(&mem->lock);

		if (pageno != mem->pages) {
			*phys = mem->phys_base + pageno * mem->page_size;
			return mem->virt_base + pageno * mem->page_size;
		}
	}

	return NULL;
}

void pcie_epc_mem_free_addr(const struct device *dev, uintptr_t phys_addr, size_t size)
{
	struct pcie_epc_mem_s *mem;
	uintptr_t pageno;
	size_t pages;

	mem = pcie_epc_mem_find(epc, phys_addr);
	if (mem == NULL) {
		pcierr("Failed to get matching window\n");
		return;
	}

	pageno = (phys_addr - mem->phys_base) / mem->page_size;
	pages = div_round_up(size, mem->page_size);

	nxmutex_lock(&mem->lock);
	bitmap_release_region(mem->bitmap, pageno, pages);
	nxmutex_unlock(&mem->lock);
}
