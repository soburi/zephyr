/****************************************************************************
 * include/nuttx/pci/pci_epf.h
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

#ifndef __INCLUDE_NUTTX_PCI_PCI_EPF_H
#define __INCLUDE_NUTTX_PCI_PCI_EPF_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <nuttx/arch.h>
#include <nuttx/compiler.h>
#include <nuttx/mutex.h>
#include <nuttx/pci/pci_regs.h>
#include <nuttx/queue.h>

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/****************************************************************************
 * Public Types
 ****************************************************************************/

/**
 * @brief Represents standard configuration header
 */
struct pcie_epf_header_s {
	/** Identifies device manufacturer */
	uint16_t vendorid;
	/** Identifies a particular device */
	uint16_t deviceid;
	/** Specifies a device-specific revision identifier */
	uint8_t revid;
	/** Identifies a specific register-level programming interface */
	uint8_t progif_code;
	/** Identifies more specifically the function of the device */
	uint8_t subclass_code;
	/** Broadly classifies the type of function the device performs */
	uint8_t baseclass_code;
	/** Specifies the system cacheline size in units of DWORDs */
	uint8_t cache_line_size;
	/** Interrupt pin the device (or device function) uses */
	uint8_t interrupt_pin;
	/** Vendor of the add-in card or subsystem */
	uint16_t subsys_vendor_id;
	/** Id specific to vendor */
	uint16_t subsys_id;
};

/**
 * @brief Represents the BAR of EPF device
 */
struct pcie_epf_bar_s {
	/** Physical address that should be mapped to the BAR */
	uintptr_t phys_addr;
	/** Virtual address corresponding to the phys_addr */
	void *addr;
	/** The size of the address space present in BAR */
	size_t size;
	/** BAR number */
	int barno;
	/** Flags that are set for the BAR */
	int flags;
};

struct pcie_epf_device_id_s {
	char name[32];
	unsigned long driver_data;
};

/**
 * @brief Represents the PCI EPF device
 *
 * name: The name of the PCI EPF device
 * driver: The EPF driver to which this EPF device is bound
 * id: Pointer to the EPF device ID
 * node: To add pci_epf as a queue of PCI endpoint functions to
 *   pcie_epc_ctrl_s
 * lock: mutex to protect pcie_epf_ops_s
 * priv: The private data
 */

struct pcie_epf_device_s {
	const char *name;
	const char *epc_name;
	/** Represents standard configuration header */
	struct pcie_epf_header_s *header;
	/** Represents the BAR of EPF device */
	struct pcie_epf_bar_s bar[PCI_STD_NUM_BARS];
	/** Number of MSI interrupts required by this function */
	uint8_t msi_interrupts;
	/** Number of MSI-X interrupts required by this function */
	uint16_t msix_interrupts;
	/** Unique (physical) function number within this endpoint device */
	uint8_t funcno;

	/** The EPC device to which this EPF device is bound */
	struct pcie_epc_ctrl_s *epc;
	struct pcie_epf_driver_s *driver;
	const struct pcie_epf_device_id_s *id;
	dq_entry_t node;
	dq_entry_t epc_node;

	/* Mutex to protect against concurrent access of pcie_epf_ops_s */

	mutex_t lock;
	/** Indicates if bind notification to function driver has been invoked */
	bool is_bound;
	/** Callbacks for capturing the EPC events */
	const struct pcie_epc_event_ops_s *event_ops;
	void *priv;
};

/**
 * @brief Set of function pointers for performing EPF operations
 */
struct pcie_epf_ops_s {
	/** Ops to perform when a EPC device has been bound to EPF device */
	int (*bind)(struct pcie_epf_device_s *epf);
	/** Ops to perform when a binding has been lost between a EPC device and EPF device */
	void (*unbind)(struct pcie_epf_device_s *epf);
};

/**
 * @brief Callbacks for capturing the EPC events
 *
 */
struct pcie_epc_event_ops_s {
	/** Callback for the EPC initialization complete event */
	void (*core_init)(struct pcie_epf_device_s *epf);
	/** Callback for the EPC link up event */
	void (*link_up)(struct pcie_epf_device_s *epf);
	/** Callback for the EPC link down event */
	void (*link_down)(struct pcie_epf_device_s *epf);
	/** Callback for the EPC BME (Bus Master Enable) event */
	void (*bme)(struct pcie_epf_device_s *epf);
};

/**
 * @brief Represents the MSIX table entry structure
 */
struct pcie_epf_msix_tbl_s {
	/** Writes to this address will trigger MSIX interrupt in host */
	uint64_t msg_addr;
	/** Data that should be written to msg_addr to trigger MSIX interrupt */
	uint32_t msg_data;
	/** Identifies if the function is prohibited from sending a message
	 *  using this MSIX table entry
	 */
	uint32_t vector_ctrl;
};

/**
 *   This function is used to allocate memory for the PCI EPF register
 * space.
 *
 *   Invoke to allocate memory for the PCI EPF register space.
 *
 * @param epf   The EPF device to whom allocate the memory
 * @param barno The BAR number corresponding to the allocated register space
 * @param size  The size of the memory that has to be allocated
 * @param align Alignment size for the allocation region
 *
 * @return space address malloced if success, otherwise NULL
 */
void *pcie_epf_alloc_space(struct pcie_epf_device_s *epf, int barno, size_t size, size_t align);

/**
 * @brief Free the allocated PCI EPF register space
 *
 * @param epf   The EPF device from whom to free the memory
 * @param barno The BAR number corresponding to the register space
 * @param addr  The virtual address of the PCI EPF register space
 */
void pcie_epf_free_space(struct pcie_epf_device_s *epf, int barno, void *addr);

#endif /* __INCLUDE_NUTTX_PCI_PCI_EPF_H */
