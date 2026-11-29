/*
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
 * SPDX-FileCopyrightText: Copyright The Apache NuttX Contributors
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 *
 * Ported from NuttX 13.1.0 (2b5c0de5e933281c209f954a63b99cf10c132346).
 * https://github.com/apache/nuttx/blob/nuttx-13.1.0/drivers/pci/pci_qemu_epc.c
 */

#define DT_DRV_COMPAT qemu_pcie_epc

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/sys/device_mmio.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/util.h>
#include <zephyr/drivers/pcie/pcie.h>
#include <zephyr/drivers/pcie/endpoint/pcie_epc.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(pcie_qemu_epc, CONFIG_PCIE_EP_LOG_LEVEL);

/* Byte offsets and fields used by the emulated PCI configuration space. */
#define PCI_VENDOR_ID             0x00U
#define PCI_DEVICE_ID             0x02U
#define PCI_REVISION_ID           0x08U
#define PCI_CLASS_PROG            0x09U
#define PCI_CLASS_DEVICE          0x0aU
#define PCI_CACHE_LINE_SIZE       0x0cU
#define PCI_HEADER_TYPE           0x0eU
#define PCI_HEADER_TYPE_NORMAL    0U
#define PCI_SUBSYSTEM_VENDOR_ID   0x2cU
#define PCI_SUBSYSTEM_ID          0x2eU
#define PCI_INTERRUPT_PIN         0x3dU
#define PCI_MSI_FLAGS             2U
#define PCI_MSI_FLAGS_ENABLE      0x0001U
#define PCI_MSI_FLAGS_QMASK       0x000eU
#define PCI_MSI_FLAGS_QMASK_SHIFT 0x0001U
#define PCI_MSI_FLAGS_QSIZE       0x0070U
#define PCI_MSI_FLAGS_QSIZE_SHIFT 0x0004U
#define PCI_MSI_FLAGS_64BIT       0x0080U
#define PCI_MSI_ADDRESS_LO        4U
#define PCI_MSI_DATA_32           8U
#define PCI_MSI_DATA_64           12U
#define PCI_MSIX_FLAGS            2U
#define PCI_MSIX_FLAGS_QSIZE      0x07ffU
#define PCI_MSIX_FLAGS_ENABLE     0x8000U
#define PCI_MSIX_TABLE            4U
#define PCI_MSIX_TABLE_BIR        0x00000007U
#define PCI_MSIX_TABLE_OFFSET     0xfffffff8U
#define PCI_MSIX_PBA              8U
#define PCI_MSIX_ENTRY_DATA       8U

/* The epc register description */

#define QEMU_EPC_BAR_CTRL    0
#define QEMU_EPC_BAR_PCI_CFG 1
#define QEMU_EPC_BAR_BAR_CFG 2
#define QEMU_EPC_BAR_WINDOW  3

#define QEMU_EPC_CTRL_OFF_START       0x00
#define QEMU_EPC_CTRL_OFF_WIN_START   0x08
#define QEMU_EPC_CTRL_OFF_WIN_SIZE    0x10
#define QEMU_EPC_CTRL_OFF_IRQ_TYPE    0x18
#define QEMU_EPC_CTRL_OFF_IRQ_NUM     0x1c
#define QEMU_EPC_CTRL_OFF_OB_MAP_MASK 0x20
#define QEMU_EPC_CTRL_OFF_OB_IDX      0x24
#define QEMU_EPC_CTRL_OFF_OB_MAP_PHYS 0x28
#define QEMU_EPC_CTRL_OFF_OB_MAP_PCI  0x30
#define QEMU_EPC_CTRL_OFF_OB_MAP_SIZE 0x38

#define QEMU_EPC_BAR_CFG_OFF_MASK      0x00
#define QEMU_EPC_BAR_CFG_OFF_NUMBER    0x01
#define QEMU_EPC_BAR_CFG_OFF_FLAGS     0x02
#define QEMU_EPC_BAR_CFG_OFF_RSV       0x04
#define QEMU_EPC_BAR_CFG_OFF_PHYS_ADDR 0x08
#define QEMU_EPC_BAR_CFG_OFF_SIZE      0x10
#define QEMU_EPC_BAR_CFG_SIZE          0x8000

#define QEMU_EPC_BAR_CFG_MSI  0x40
#define QEMU_EPC_BAR_CFG_MSIX 0x60

#define QEMU_EPC_CONFIG_SPACE_SIZE 0x1000
#define QEMU_EPC_MAX_FUNCTIONS     1U
#define QEMU_EPC_ALIGN_PAGE_SIZE   0x1000

#define QEMU_EPC_NUM_OB_WINDOWS 32

/* ABI version of the device model, EPC1 when it can stop the link */
#define QEMU_EPC_ACCESS_ABI      0x50U
#define QEMU_EPC_ACCESS_ABI_EPC1 0x45504331U

struct qemu_epc_s {
	/* Must stay first, the device data starts with the EPC control */
	struct pcie_epc_ctrl epc;
	struct pcie_dev *pdev;
	mm_reg_t ctl_base;
	mm_reg_t cfg_base;
	mm_reg_t bar_base;
	uintptr_t ob_phys[QEMU_EPC_NUM_OB_WINDOWS];
	void *msi_vaddr;
	uintptr_t msi_paddr;
	uint32_t msi_data;
	void *msix_vaddr;
	void *msix_vob;
	uintptr_t msix_pob;
	struct pcie_epc_mem mem;
	struct pcie_epc_features features;
	/* The device model implements the EPC1 ABI, which can stop the link */
	bool epc1;
};

BUILD_ASSERT(offsetof(struct qemu_epc_s, epc) == 0,
	     "the EPC control structure must be the first member");

K_HEAP_DEFINE(g_qemu_epc_dmaheap, CONFIG_PCIE_EPC_QEMU_DMA_HEAP_SIZE);

SYS_BITARRAY_DEFINE_STATIC(g_qemu_epc_ob_bitmap, CONFIG_PCIE_EPC_QEMU_WINDOW_PAGES);

static const struct pcie_epc_features g_qemu_epc_features = {
	.linkup_notifier = false,
	.core_init_notifier = false,
	.msi_capable = false,
	.msix_capable = false,
};

struct qemu_epc_config_s {
	/* Must stay first, the device config starts with the EPC config */
	struct pcie_epc_config epc;
	struct pcie_dev *pcie;
};

BUILD_ASSERT(offsetof(struct qemu_epc_config_s, epc) == 0,
	     "the EPC config must be the first member");

static void qemu_epc_ctl_write8(struct qemu_epc_s *qep, unsigned int offset, uint8_t value)
{
	sys_write8(value, qep->ctl_base + offset);
}

static void qemu_epc_ctl_write32(struct qemu_epc_s *qep, unsigned int offset, uint32_t value)
{
	sys_write32(value, qep->ctl_base + offset);
}

static void qemu_epc_ctl_write64(struct qemu_epc_s *qep, unsigned int offset, uint64_t value)
{
	sys_write64(value, qep->ctl_base + offset);
}

static uint32_t qemu_epc_ctl_read32(struct qemu_epc_s *qep, unsigned int offset)
{
	return sys_read32(qep->ctl_base + offset);
}

static uint64_t qemu_epc_ctl_read64(struct qemu_epc_s *qep, unsigned int offset)
{
	return sys_read64(qep->ctl_base + offset);
}

static uint16_t qemu_epc_cfg_read16(struct qemu_epc_s *qep, unsigned int offset)
{
	return sys_read16(qep->cfg_base + offset);
}

static uint32_t qemu_epc_cfg_read32(struct qemu_epc_s *qep, unsigned int offset)
{
	return sys_read32(qep->cfg_base + offset);
}

static uint64_t qemu_epc_cfg_read64(struct qemu_epc_s *qep, unsigned int offset)
{
	return sys_read64(qep->cfg_base + offset);
}

static void qemu_epc_cfg_write8(struct qemu_epc_s *qep, unsigned int offset, uint8_t value)
{
	sys_write8(value, qep->cfg_base + offset);
}

static void qemu_epc_cfg_write16(struct qemu_epc_s *qep, unsigned int offset, uint16_t value)
{
	sys_write16(value, qep->cfg_base + offset);
}

static void qemu_epc_cfg_write32(struct qemu_epc_s *qep, unsigned int offset, uint32_t value)
{
	sys_write32(value, qep->cfg_base + offset);
}

static uint8_t qemu_epc_bar_cfg_read8(struct qemu_epc_s *qep, unsigned int offset)
{
	return sys_read8(qep->bar_base + offset);
}

static void qemu_epc_bar_cfg_write8(struct qemu_epc_s *qep, unsigned int offset, uint8_t value)
{
	sys_write8(value, qep->bar_base + offset);
}

static void qemu_epc_bar_cfg_write64(struct qemu_epc_s *qep, unsigned int offset, uint64_t value)
{
	sys_write64(value, qep->bar_base + offset);
}

static uint32_t qemu_epc_func_base(struct qemu_epc_s *qep, uint8_t funcno)
{
	ARG_UNUSED(qep);

	return QEMU_EPC_CONFIG_SPACE_SIZE * funcno;
}

static int qemu_epc_write_header(const struct device *dev, uint8_t funcno,
				 struct pcie_epf_header *hdr)
{
	struct qemu_epc_s *qep = dev->data;
	uint32_t base;

	base = qemu_epc_func_base(qep, funcno);
	qemu_epc_cfg_write16(qep, base + PCI_VENDOR_ID, hdr->vendorid);
	qemu_epc_cfg_write16(qep, base + PCI_DEVICE_ID, hdr->deviceid);
	qemu_epc_cfg_write8(qep, base + PCI_REVISION_ID, hdr->revid);
	qemu_epc_cfg_write8(qep, base + PCI_CLASS_PROG, hdr->progif_code);
	qemu_epc_cfg_write8(qep, base + PCI_HEADER_TYPE, PCI_HEADER_TYPE_NORMAL);
	qemu_epc_cfg_write8(qep, base + PCI_CLASS_DEVICE, hdr->subclass_code);
	qemu_epc_cfg_write8(qep, base + PCI_CLASS_DEVICE + 1U, hdr->baseclass_code);
	qemu_epc_cfg_write8(qep, base + PCI_CACHE_LINE_SIZE, hdr->cache_line_size);
	qemu_epc_cfg_write16(qep, base + PCI_SUBSYSTEM_VENDOR_ID, hdr->subsys_vendor_id);
	qemu_epc_cfg_write16(qep, base + PCI_SUBSYSTEM_ID, hdr->subsys_id);
	qemu_epc_cfg_write8(qep, base + PCI_INTERRUPT_PIN, hdr->interrupt_pin);

	return 0;
}

static int qemu_epc_set_bar(const struct device *dev, uint8_t funcno, struct pcie_epf_bar *bar)
{
	struct qemu_epc_s *qep = dev->data;
	uint32_t base;
	uint8_t mask;

	base = qemu_epc_func_base(qep, funcno);
	qemu_epc_bar_cfg_write8(qep, base + QEMU_EPC_BAR_CFG_OFF_NUMBER, bar->barno);
	qemu_epc_bar_cfg_write64(qep, base + QEMU_EPC_BAR_CFG_OFF_PHYS_ADDR, bar->phys_addr);
	qemu_epc_bar_cfg_write64(qep, base + QEMU_EPC_BAR_CFG_OFF_SIZE, bar->size);
	qemu_epc_bar_cfg_write8(qep, base + QEMU_EPC_BAR_CFG_OFF_FLAGS, bar->flags);
	mask = qemu_epc_bar_cfg_read8(qep, base + QEMU_EPC_BAR_CFG_OFF_MASK) | BIT(bar->barno);
	qemu_epc_bar_cfg_write8(qep, base + QEMU_EPC_BAR_CFG_OFF_MASK, mask);

	return 0;
}

static void qemu_epc_clear_bar(const struct device *dev, uint8_t funcno, struct pcie_epf_bar *bar)
{
	struct qemu_epc_s *qep = dev->data;
	uint32_t base;
	uint8_t mask;

	base = qemu_epc_func_base(qep, funcno);
	mask = qemu_epc_bar_cfg_read8(qep, base + QEMU_EPC_BAR_CFG_OFF_MASK) & ~BIT(bar->barno);
	qemu_epc_bar_cfg_write8(qep, base + QEMU_EPC_BAR_CFG_OFF_MASK, mask);
}

static int qemu_epc_map_addr(const struct device *dev, uint8_t funcno, uintptr_t addr,
			     uint64_t pci_addr, size_t size)
{
	struct qemu_epc_s *qep = dev->data;
	uint32_t idx = 0;
	uint32_t base;
	uint32_t mask;

	base = qemu_epc_func_base(qep, funcno);
	mask = qemu_epc_ctl_read32(qep, base + QEMU_EPC_CTRL_OFF_OB_MAP_MASK);
	while ((mask & BIT(idx)) != 0U) {
		if (++idx >= QEMU_EPC_NUM_OB_WINDOWS) {
			return -ENOMEM;
		}
	}

	qemu_epc_ctl_write32(qep, base + QEMU_EPC_CTRL_OFF_OB_IDX, idx);
	qemu_epc_ctl_write64(qep, base + QEMU_EPC_CTRL_OFF_OB_MAP_PHYS, addr);
	qemu_epc_ctl_write64(qep, base + QEMU_EPC_CTRL_OFF_OB_MAP_PCI, pci_addr);
	qemu_epc_ctl_write64(qep, base + QEMU_EPC_CTRL_OFF_OB_MAP_SIZE, size);
	qemu_epc_ctl_write32(qep, base + QEMU_EPC_CTRL_OFF_OB_MAP_MASK, mask | BIT(idx));
	qep->ob_phys[idx] = addr;

	return 0;
}

static void qemu_epc_unmap_addr(const struct device *dev, uint8_t funcno, uintptr_t addr)
{
	struct qemu_epc_s *qep = dev->data;
	uint32_t base;
	uint32_t mask;
	int i;

	base = qemu_epc_func_base(qep, funcno);
	mask = qemu_epc_ctl_read32(qep, base + QEMU_EPC_CTRL_OFF_OB_MAP_MASK);
	for (i = 0; i < QEMU_EPC_NUM_OB_WINDOWS; i++) {
		if (qep->ob_phys[i] == addr) {
			mask &= ~BIT(i);
			qemu_epc_ctl_write32(qep, base + QEMU_EPC_CTRL_OFF_OB_MAP_MASK, mask);
			break;
		}
	}
}

static void *qemu_epc_get_bar_addr_from_funcno(const struct device *dev, uint8_t funcno,
					       uint8_t bar)
{
	struct pcie_epc_ctrl *epc = dev->data;
	struct pcie_epf_device *epf;

	SYS_DLIST_FOR_EACH_CONTAINER(&epc->epf, epf, epc_node) {
		if (epf->funcno == funcno) {
			return epf->bar[bar].addr;
		}
	}

	return NULL;
}

static int qemu_epc_get_msix(const struct device *dev, uint8_t funcno)
{
	struct qemu_epc_s *qep = dev->data;
	uint16_t flags;
	uint32_t base;

	base = qemu_epc_func_base(qep, funcno);
	flags = qemu_epc_cfg_read16(qep, base + QEMU_EPC_BAR_CFG_MSIX + PCI_MSIX_FLAGS);
	if ((flags & PCI_MSIX_FLAGS_ENABLE) == 0U) {
		return -EINVAL;
	}

	return flags & PCI_MSIX_FLAGS_QSIZE;
}

static int qemu_epc_raise_irq(const struct device *dev, uint8_t funcno, enum pcie_epc_irq_type type,
			      uint16_t interrupt_num)
{
	struct qemu_epc_s *qep = dev->data;
	uint64_t pci_addr;
	uint32_t offset;
	uint32_t data;
	uint32_t base;

	base = qemu_epc_func_base(qep, funcno);
	switch (type) {
	case PCIE_EPC_IRQ_LEGACY:
		qemu_epc_ctl_write32(qep, base + QEMU_EPC_CTRL_OFF_IRQ_TYPE, type);
		qemu_epc_ctl_write32(qep, base + QEMU_EPC_CTRL_OFF_IRQ_NUM, interrupt_num);
		return 0;
	case PCIE_EPC_IRQ_MSI:
		if (qep->msi_vaddr == NULL) {
			uint16_t flags = qemu_epc_cfg_read16(qep, base + QEMU_EPC_BAR_CFG_MSI +
									  PCI_MSI_FLAGS);

			if ((flags & PCI_MSI_FLAGS_64BIT) != 0U) {
				pci_addr = qemu_epc_cfg_read64(qep, base + QEMU_EPC_BAR_CFG_MSI +
									    PCI_MSI_ADDRESS_LO);
				qep->msi_data = qemu_epc_cfg_read32(
					qep, base + QEMU_EPC_BAR_CFG_MSI + PCI_MSI_DATA_64);
			} else {
				pci_addr = qemu_epc_cfg_read32(qep, base + QEMU_EPC_BAR_CFG_MSI +
									    PCI_MSI_ADDRESS_LO);
				qep->msi_data = qemu_epc_cfg_read32(
					qep, base + QEMU_EPC_BAR_CFG_MSI + PCI_MSI_DATA_32);
			}

			if (pci_addr == 0U || qep->msi_data == 0U) {
				return -EINVAL;
			}

			qep->msi_vaddr = pcie_epc_mem_alloc_addr(dev, &qep->msi_paddr, 0x1000);
			if (qep->msi_vaddr == NULL) {
				return -ENOMEM;
			}

			qemu_epc_map_addr(dev, funcno, qep->msi_paddr, pci_addr, 0x1000);
		}

		sys_write64(qep->msi_data, (mem_addr_t)qep->msi_vaddr);
		return 0;
	case PCIE_EPC_IRQ_MSIX:
		if (--interrupt_num > qemu_epc_get_msix(dev, funcno)) {
			return -EINVAL;
		}

		data = qemu_epc_cfg_read32(qep, base + QEMU_EPC_BAR_CFG_MSIX + PCI_MSIX_TABLE);
		offset = data & PCI_MSIX_TABLE_OFFSET;
		if (qep->msix_vaddr == NULL) {
			uint8_t bar = data & PCI_MSIX_TABLE_BIR;

			qep->msix_vaddr = qemu_epc_get_bar_addr_from_funcno(dev, funcno, bar);
			if (qep->msix_vaddr == NULL) {
				return -EINVAL;
			}

			qep->msix_vob = pcie_epc_mem_alloc_addr(dev, &qep->msix_pob, 0x1000);
			if (qep->msix_vob == NULL) {
				return -ENOMEM;
			}

			pci_addr = sys_read64((mem_addr_t)((uint8_t *)qep->msix_vaddr + offset));
			qemu_epc_map_addr(dev, funcno, qep->msix_pob, pci_addr, 0x1000);
		}

		data = sys_read32((mem_addr_t)((uint8_t *)qep->msix_vaddr + offset +
					       interrupt_num * PCIE_MSIR_TABLE_ENTRY_SIZE +
					       PCI_MSIX_ENTRY_DATA));
		sys_write64(data, (mem_addr_t)qep->msix_vob);
		return 0;
	default:
		LOG_ERR("Failed to raise IRQ, unknown type");
		return -EINVAL;
	}
}

static int qemu_epc_start(const struct device *dev)
{
	struct qemu_epc_s *qep = dev->data;

	qemu_epc_ctl_write8(qep, QEMU_EPC_CTRL_OFF_START, 1);
	return 0;
}

static const struct pcie_epc_features *qemu_epc_get_features(const struct device *dev,
							     uint8_t funcno)
{
	struct qemu_epc_s *qep = dev->data;

	ARG_UNUSED(funcno);
	return &qep->features;
}

static int qemu_epc_get_msi(const struct device *dev, uint8_t funcno)
{
	struct qemu_epc_s *qep = dev->data;
	uint16_t flags;
	uint32_t base;

	base = qemu_epc_func_base(qep, funcno);
	flags = qemu_epc_cfg_read16(qep, base + QEMU_EPC_BAR_CFG_MSI + PCI_MSI_FLAGS);
	if ((flags & PCI_MSI_FLAGS_ENABLE) == 0U) {
		LOG_ERR("msi is not enabled");
		return -EINVAL;
	}

	return (flags & PCI_MSI_FLAGS_QSIZE) >> PCI_MSI_FLAGS_QSIZE_SHIFT;
}

static int qemu_epc_set_msi(const struct device *dev, uint8_t funcno, uint8_t interrupts)
{
	struct qemu_epc_s *qep = dev->data;
	uint16_t flags;
	uint32_t base;

	base = qemu_epc_func_base(qep, funcno);
	flags = qemu_epc_cfg_read16(qep, base + QEMU_EPC_BAR_CFG_MSI + PCI_MSI_FLAGS);
	flags |= (interrupts << PCI_MSI_FLAGS_QMASK_SHIFT) & PCI_MSI_FLAGS_QMASK;
	qemu_epc_cfg_write16(qep, base + QEMU_EPC_BAR_CFG_MSI + PCI_MSI_FLAGS, flags);
	return 0;
}

static int qemu_epc_set_msix(const struct device *dev, uint8_t funcno, uint16_t interrupts,
			     int barno, uint32_t offset)
{
	struct qemu_epc_s *qep = dev->data;
	uint32_t data;
	uint16_t flags;
	uint32_t base;

	base = qemu_epc_func_base(qep, funcno);
	flags = qemu_epc_cfg_read16(qep, base + QEMU_EPC_BAR_CFG_MSIX + PCI_MSIX_FLAGS);
	flags &= ~PCI_MSIX_FLAGS_QSIZE;
	flags |= interrupts;
	qemu_epc_cfg_write16(qep, base + QEMU_EPC_BAR_CFG_MSIX + PCI_MSIX_FLAGS, flags);
	data = offset | barno;
	qemu_epc_cfg_write32(qep, base + QEMU_EPC_BAR_CFG_MSIX + PCI_MSIX_TABLE, data);
	data = (offset + (interrupts * PCIE_MSIR_TABLE_ENTRY_SIZE)) | barno;
	qemu_epc_cfg_write32(qep, base + QEMU_EPC_BAR_CFG_MSIX + PCI_MSIX_PBA, data);

	return 0;
}

static int qemu_epc_stop(const struct device *dev)
{
	struct qemu_epc_s *qep = dev->data;

	if (!qep->epc1) {
		return -ENOTSUP;
	}
	qemu_epc_ctl_write8(qep, QEMU_EPC_CTRL_OFF_START, 0);
	return 0;
}

static DEVICE_API(pcie_epc, qemu_epc_api) = {
	.write_header = qemu_epc_write_header,
	.set_bar = qemu_epc_set_bar,
	.clear_bar = qemu_epc_clear_bar,
	.map_addr = qemu_epc_map_addr,
	.unmap_addr = qemu_epc_unmap_addr,
	.raise_irq = qemu_epc_raise_irq,
	.start = qemu_epc_start,
	.stop = qemu_epc_stop,
	.get_features = qemu_epc_get_features,
	.set_msi = qemu_epc_set_msi,
	.get_msi = qemu_epc_get_msi,
	.set_msix = qemu_epc_set_msix,
	.get_msix = qemu_epc_get_msix,
};

static int qemu_epc_map_bar(pcie_bdf_t bdf, uint8_t barno, mm_reg_t *base, size_t *size)
{
	struct pcie_bar mbar;

	if (!pcie_get_mbar(bdf, barno, &mbar)) {
		return -ENODEV;
	}

	device_map(base, mbar.phys_addr, mbar.size, K_MEM_CACHE_NONE);
	if (size != NULL) {
		*size = mbar.size;
	}

	return 0;
}

static int qemu_epc_init(const struct device *dev)
{
	const struct qemu_epc_config_s *cfg = dev->config;
	struct qemu_epc_s *qep = dev->data;
	size_t ctl_size;
	size_t win_pages;
	uintptr_t phys;
	mm_reg_t virt;
	size_t size;
	int ret;

	if (cfg->pcie->bdf == PCIE_BDF_NONE) {
		LOG_ERR("QEMU EPC device not found");
		return -ENODEV;
	}

	pcie_set_cmd(cfg->pcie->bdf, PCIE_CONF_CMDSTAT_MEM | PCIE_CONF_CMDSTAT_MASTER, true);

	ret = qemu_epc_map_bar(cfg->pcie->bdf, QEMU_EPC_BAR_PCI_CFG, &qep->cfg_base, NULL);
	if (ret != 0) {
		LOG_ERR("Cannot map device registers");
		return ret;
	}

	ret = qemu_epc_map_bar(cfg->pcie->bdf, QEMU_EPC_BAR_BAR_CFG, &qep->bar_base, NULL);
	if (ret != 0) {
		LOG_ERR("Cannot map device register for bar");
		return ret;
	}

	ret = qemu_epc_map_bar(cfg->pcie->bdf, QEMU_EPC_BAR_CTRL, &qep->ctl_base, &ctl_size);
	if (ret != 0) {
		LOG_ERR("Cannot map ctrl register");
		return ret;
	}

	qep->pdev = cfg->pcie;
	qep->features = g_qemu_epc_features;
	qep->epc1 = ctl_size >= QEMU_EPC_ACCESS_ABI + sizeof(uint32_t) &&
		    qemu_epc_ctl_read32(qep, QEMU_EPC_ACCESS_ABI) == QEMU_EPC_ACCESS_ABI_EPC1;

	ret = pcie_epc_init(dev, &g_qemu_epc_dmaheap);
	if (ret != 0) {
		LOG_ERR("Failed to initialize the EPC control");
		return ret;
	}

	phys = qemu_epc_ctl_read64(qep, QEMU_EPC_CTRL_OFF_WIN_START);
	size = qemu_epc_ctl_read64(qep, QEMU_EPC_CTRL_OFF_WIN_SIZE);

	/* The backing bitmap is statically sized, clamp the usable part of
	 * the window accordingly.
	 */
	win_pages = MIN(size / QEMU_EPC_ALIGN_PAGE_SIZE, CONFIG_PCIE_EPC_QEMU_WINDOW_PAGES);
	size = win_pages * QEMU_EPC_ALIGN_PAGE_SIZE;

	device_map(&virt, phys, size, K_MEM_CACHE_NONE);

	qep->mem = (struct pcie_epc_mem){
		.virt_base = (void *)virt,
		.phys_base = phys,
		.size = size,
		.page_size = QEMU_EPC_ALIGN_PAGE_SIZE,
		.bitmap = &g_qemu_epc_ob_bitmap,
	};
	ret = pcie_epc_mem_multi_init(dev, &qep->mem, 1);
	if (ret != 0) {
		LOG_ERR("epc mem init error");
		return ret;
	}

	return 0;
}

#define QEMU_EPC_DEVICE_INIT(n)                                                                    \
	BUILD_ASSERT(n == 0, "only one QEMU EPC instance is supported");                           \
	BUILD_ASSERT(DT_INST_PROP(n, max_functions) <= QEMU_EPC_MAX_FUNCTIONS,                     \
		     "too many functions for the QEMU EPC");                                       \
	DEVICE_PCIE_INST_DECLARE(n);                                                               \
	static struct qemu_epc_s qemu_epc_data_##n;                                                \
	static const struct qemu_epc_config_s qemu_epc_config_##n = {                              \
		DEVICE_PCIE_INST_INIT(n, pcie),                                                    \
		.epc = PCIE_EPC_DT_INST_CONFIG_INIT(n),                                            \
	};                                                                                         \
	DEVICE_DT_INST_DEFINE(n, qemu_epc_init, NULL, &qemu_epc_data_##n, &qemu_epc_config_##n,    \
			      POST_KERNEL, CONFIG_PCIE_EPC_INIT_PRIORITY, &qemu_epc_api);

DT_INST_FOREACH_STATUS_OKAY(QEMU_EPC_DEVICE_INIT)
