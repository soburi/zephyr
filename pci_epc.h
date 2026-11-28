/****************************************************************************
 * include/nuttx/pci/pci_epc.h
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

#ifndef __INCLUDE_NUTTX_PCI_PCIE_EPC_H
#define __INCLUDE_NUTTX_PCI_PCIE_EPC_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/mutex.h>
#include <nuttx/pci/pci_epf.h>
#include <nuttx/pci/pci_regs.h>
#include <nuttx/queue.h>
#include <stdbool.h>

/****************************************************************************
 * Public Types
 ****************************************************************************/

enum pcie_epc_irq_type {
	PCIE_EPC_IRQ_UNKNOWN,
	PCIE_EPC_IRQ_LEGACY,
	PCIE_EPC_IRQ_MSI,
	PCIE_EPC_IRQ_MSIX,
};

/* struct pcie_epc_features_s - Features supported by a EPC device per
 * function
 *
 * linkup_notifier: Indicate if the EPC device can notify EPF driver on link
 *   up
 * core_init_notifier: Indicate cores that can notify about their
 *   vailability for initialization
 * msi_capable: Indicate if the endpoint function has MSI capability
 * msix_capable: Indicate if the endpoint function has MSI-X capability
 * bar_reserved: Bitmap to indicate reserved BAR unavailable to function
 *   driver
 * bar_fixed_64bit: Bitmap to indicate fixed 64bit BARs
 * bar_fixed_size: Array specifying the size supported by each BAR
 * align: Alignment size required for BAR buffer allocation
 */
struct pcie_epc_features_s {
	unsigned int linkup_notifier: 1;
	unsigned int core_init_notifier: 1;
	unsigned int msi_capable: 1;
	unsigned int msix_capable: 1;
	uint8_t bar_reserved;
	uint8_t bar_fixed_64bit;
	uint64_t bar_fixed_size[PCI_STD_NUM_BARS];
	size_t align;
};

/* struct pcie_epc_ops_s - Set of function pointers for performing EPC
 * operations
 *
 * write_header: Ops to populate configuration space header
 * set_bar: Ops to configure the BAR
 * clear_bar: Ops to reset the BAR
 * map_addr: Ops to map CPU address to PCI address
 * unmap_addr: Ops to unmap CPU address and PCI address
 * set_msi: Ops to set the requested number of MSI interrupts in the MSI
 *   capability register
 * get_msi: Ops to get the number of MSI interrupts allocated by the RC from
 *   the MSI capability register
 * set_msix: Ops to set the requested number of MSI-X interrupts in the
 *   MSI-X capability register
 * get_msix: Ops to get the number of MSI-X interrupts allocated by the RC
 *   from the MSI-X capability register
 * raise_irq: Ops to raise a legacy, MSI or MSI-X interrupt
 * map_msi_irq: Ops to map physical address to MSI address and return MSI
 *   data
 * start: Ops to start the PCI link
 * stop: Ops to stop the PCI link
 * get_features: Ops to get the features supported by the EPC
 * dma_xfer: Ops to transfer data between mapped Host memory and device
 *   memory with "System DMA"
 */
struct pcie_epc_ops_s {
	int (*write_header)(const struct device *dev, uint8_t funcno, struct pcie_epf_header_s *hdr);
	int (*set_bar)(const struct device *dev, uint8_t funcno, struct pcie_epf_bar_s *bar);
	void (*clear_bar)(const struct device *dev, uint8_t funcno, struct pcie_epf_bar_s *bar);
	int (*map_addr)(const struct device *dev, uint8_t funcno, uintptr_t addr, uint64_t pci_addr,
			size_t size);
	void (*unmap_addr)(const struct device *dev, uint8_t funcno, uintptr_t addr);
	int (*set_msi)(const struct device *dev, uint8_t funcno, uint8_t interrupts);
	int (*get_msi)(const struct device *dev, uint8_t funcno);
	int (*set_msix)(const struct device *dev, uint8_t funcno, uint16_t interrupts, int barno,
			uint32_t offset);
	int (*get_msix)(const struct device *dev, uint8_t funcno);
	int (*raise_irq)(const struct device *dev, uint8_t funcno, enum pcie_epc_irq_type type,
			 uint16_t interrupt_num);
	int (*map_msi_irq)(const struct device *dev, uint8_t funcno, uintptr_t phys_addr,
			   uint8_t interrupt_num, uint32_t entry_size, uint32_t *msi_data,
			   uint32_t *msi_addr_offset);
	int (*start)(const struct device *dev);
	void (*stop)(const struct device *dev);
	const struct pcie_epc_features_s *(*get_features)(const struct device *dev, uint8_t funcno);
	int (*dma_xfer)(const struct device *dev, uintptr_t mapped_addr, uintptr_t local_addr,
			uint32_t size, bool fromdev);
};

/* struct pcie_epc_mem_window_s - Address window of the endpoint controller
 *
 * virt_base: Virtual base address of the PCI address window
 * phys_base: Physical base address of the PCI address window
 * size: The size of the PCI address window
 * page_size: Size of each page
 */

struct pcie_epc_mem_window_s {
	void *virt_base;
	uintptr_t phys_base;
	size_t size;
	size_t page_size;
};

/* struct pcie_epc_mem_s - Address space of the endpoint controller
 *
 * virt_base: Virtual base address of the PCI address window
 * phys_base: Physical base address of the PCI address window
 * size: The size of the PCI address window
 * page_size: Size of each page
 * bitmap: Bitmap to manage the PCI address space
 * pages: Number of bits representing the address region
 * lock: Mutex to protect bitmap
 */
struct pcie_epc_mem_s {
	void *virt_base;
	uintptr_t phys_base;
	size_t size;
	size_t page_size;

	unsigned long *bitmap;
	int pages;

	/* Mutex to protect against concurrent access for memory allocation */

	mutex_t lock;
};

/* struct pcie_epc_ctrl_s - Represents the PCI EPC device
 *
 * epf: List of endpoint functions present in this EPC device
 * ops: Function pointers for performing endpoint operations
 * mem: Array of address space of the endpoint controlle
 * num_windows: Number of mem supported by device
 * max_functions: Max number of functions that can be configured in this EPC
 * node: The node of epc queue
 * dmaheap: The dma heap
 * lock: Mutex to protect pci_epc ops
 * funcno_map: Bitmap to manage physical function number
 * priv: The private data
 * name: The current epc structure name that used to bind the epf
 */

struct pcie_epc_ctrl_s {
	dq_queue_t epf;
	const struct pcie_epc_ops_s *ops;
	struct pcie_epc_mem_s *mem;
	unsigned int num_windows;
	uint8_t max_functions;
	dq_entry_t node;
	struct mm_heap_s *dmaheap;

	/* Mutex to protect against concurrent access of EP controller */

	mutex_t lock;
	unsigned long funcno_map;
	void *priv;
	char name[0];
};

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

/****************************************************************************
 * Name: pci_get_epc
 *
 * Description:
 *   This function is used to get the PCI endpoint controller.
 *
 *   Invoke to get struct pcie_epc_ctrl_s * corresponding to the device name
 * of the endpoint controller.
 *
 * Input Parameters:
 *   epc_name - Device name of the endpoint controller
 *
 * Returned Value:
 *   Return epc created if success, NULL if failed
 *
 ****************************************************************************/

struct pcie_epc_ctrl_s *pci_get_epc(const char *epc_name);

/**
 *   Helper to get unreserved BAR starting from bar.
 *
 *   Invoke to get the next unreserved BAR starting from barno that can be
 * used for endpoint function. For any incorrect value in bar_reserved return
 * '0'.
 *
 * Input Parameters:
 *   epc_features - pcie_epc_features_s structure that holds the reserved bar
 * bitmap
 *   barno        - The starting BAR number from where unreserved BAR should
 * be searched
 *
 * Returned Value:
 *    Return the member of if success, negative if failed
 */
int pcie_epc_get_next_free_bar(const struct pcie_epc_features_s *epc_features, int barno);

/**
 *   Helper to get first unreserved BAR.
 *
 *   Invoke to get the first unreserved BAR that can be used by the endpoint
 * function. For any incorrect value in bar_reserved return '0'.
 *
 * Input Parameters:
 *   epc_features - pcie_epc_features_s structure that holds the reserved bar
 * bitmap
 *
 * Returned Value:
 *    Return the member if success, negative if failed
 */
#define pcie_epc_get_first_free_bar(f) pcie_epc_get_next_free_bar(f, 0)

/**
 *   This function is used to get the features supported by EPC.
 *
 *   Invoke to get the features provided by the EPC which may be
 * specific to an endpoint function. Returns pcie_epc_features_s on success
 * and NULL for any failures.
 *
 * Input Parameters:
 *   epc     - The features supported by *this* EPC device will be returned
 *   funcno  - The features supported by the EPC device specific to the
 * endpoint function with funcno will be returned
 *
 * Returned Value:
 *    Epc features if success, NULL if failed
 */
const struct pcie_epc_features_s *pcie_epc_get_features(const struct device *dev, uint8_t funcno);

/**
 *   This function is used to stop the PCI link.
 *
 *   Invoke to stop the PCI link.
 *
 * Input Parameters:
 *   epc - The link of the EPC device that has to be stopped
 *
 * Returned Value:
 *    None
 */
void pcie_epc_stop(const struct device *dev);

/**
 *   This function is used to start the PCI link.
 *
 *   Invoke to start the PCI link.
 *
 * Input Parameters:
 *   epc - The link of *this* EPC device has to be started
 *
 * Returned Value:
 *    Return 0 if success, negative if failed
 */
int pcie_epc_start(const struct device *dev);

/**
 *   This function is used to interrupt the host system.
 *
 *   Invoke to raise an legacy, MSI or MSI-X interrupt.
 *
 * Input Parameters:
 *   epc           - The EPC device which has to interrupt the host
 *   funcno        - The physical endpoint function number in the EPC device
 *   type          - Specify the type of interrupt; legacy, MSI or MSI-X
 *   interrupt_num - The MSI or MSI-X interrupt number with range (1-N)
 *
 * Returned Value:
 *    Return 0 if success, negative if failed
 */
int pcie_epc_raise_irq(const struct device *dev, uint8_t funcno, enum pcie_epc_irq_type type,
		       uint16_t interrupt_num);

/**
 * Name: pcie_epc_map_msi_irq
 *
 * Description:
 *   Map physical address to MSI address and return MSI data.
 *
 *   Invoke to map physical address to MSI address and return MSI data. The
 * physical address should be an address in the outbound region. This is
 * required to implement doorbell functionality of NTB wherein EPC on either
 * side of the interface (primary and secondary) can directly write to the
 * physical address (in outbound region) of the other interface to ring
 * doorbell.
 *
 * Input Parameters:
 *   epc             - The EPC device which has to interrupt the host
 *   funcno          - The physical endpoint function number in the EPC
 * device
 *   phys_addr       - The physical address of the outbound region
 *   interrupt_num   - The MSI or MSI-X interrupt number with range (1-N)
 *   entry_size      - Size of Outbound address region for each interrupt
 *   msi_data        - The data that should be written in order to raise MSI
 * interrupt with interrupt number as 'interrupt num'
 *   msi_addr_offset - Offset of MSI address from the aligned outbound
 * address to which the MSI address is mapped
 *
 * Returned Value:
 *    Return 0 if success, negative if failed
 */
int pcie_epc_map_msi_irq(const struct device *dev, uint8_t funcno, uintptr_t phys_addr,
			 uint8_t interrupt_num, uint32_t entry_size, uint32_t *msi_data,
			 uint32_t *msi_addr_offset);

/**
 *   Get the number of MSI interrupt numbers allocated.
 *
 *   Invoke to get the number of MSI interrupts allocated by the RC.
 *
 * Input Parameters:
 *   epc     - The EPC device to which MSI interrupts was requested
 *   funcno  - The physical endpoint function number in the EPC device
 *
 * Returned Value:
 *    Return interrupt number if success, negative if failed
 */
int pcie_epc_get_msi(const struct device *dev, uint8_t funcno);

/**
 *   Set the number of MSI interrupt numbers required.
 *
 *   Invoke to set the required number of MSI interrupts.
 *
 * Input Parameters:
 *   epc        - The EPC device on which MSI has to be configured
 *   funcno     - The physical endpoint function number in the EPC device
 *   interrupts - Number of MSI interrupts required by the EPF
 *
 * Returned Value:
 *    Return 0 if success, negative if failed
 */
int pcie_epc_set_msi(const struct device *dev, uint8_t funcno, uint8_t interrupts);

/**
 *   Get the number of MSI-X interrupt numbers allocated.
 *
 *   Invoke to get the number of MSI-X interrupts allocated by the RC.
 *
 * Input Parameters:
 *   epc     - The EPC device to which MSI-X interrupts was requested
 *   funcno  - The physical endpoint function number in the EPC device
 *
 * Returned Value:
 *    Return 0 if success, negative if failed
 */
int pcie_epc_get_msix(const struct device *dev, uint8_t funcno);

/**
 *   Set the number of MSI-X interrupt numbers required.
 *
 *   Invoke to set the required number of MSI-X interrupts.
 *
 * Input Parameters:
 *   epc        - The EPC device on which MSI-X has to be configured
 *   funcno     - The physical endpoint function number in the EPC device
 *   interrupts - Number of MSI-X interrupts required by the EPF
 *   barno      - BAR where the MSI-X table resides
 *   offset     - Offset pointing to the start of MSI-X table
 *
 * Returned Value:
 *    Return interrupt + 1 number if success, negative if failed
 */
int pcie_epc_set_msix(const struct device *dev, uint8_t funcno, uint16_t interrupts, int barno,
		      uint32_t offset);

/**
 *   Unmap CPU address from PCI address.
 *
 *   Invoke to unmap the CPU address from PCI address.
 *
 * Input Parameters:
 *   epc       - The EPC device on which address is allocated
 *   funcno    - The physical endpoint function number in the EPC device
 *   phys_addr - Physical address of the local systeme
 */
void pcie_epc_unmap_addr(const struct device *dev, uint8_t funcno, uintptr_t phys_addr);

/**
 *   Map CPU address to PCI address.
 *
 *   Invoke to map CPU address with PCI address.
 *
 * Input Parameters:
 *   epc       - The EPC device on which address is allocated
 *   funcno    - The physical endpoint function number in the EPC device
 *   phys_addr - Physical address of the local system
 *   pci_addr  - PCI address to which the physical address should be mapped
 *   size      - The size of the allocation
 *
 * Returned Value:
 *    Return 0 if success, negative if failed
 */
int pcie_epc_map_addr(const struct device *dev, uint8_t funcno, uintptr_t phys_addr,
		      uint64_t pci_addr, size_t size);

/**
 *   Reset the BAR.
 *
 *   Invoke to reset the BAR of the endpoint device.
 *
 *   epc     - The EPC device for which the BAR has to be cleared
 *   funcno  - The physical endpoint function number in the EPC device
 *   bar     - The struct bar that contains the BAR information
 */
void pcie_epc_clear_bar(const struct device *dev, uint8_t funcno, struct pcie_epf_bar_s *bar);

/**
 *   Configure BAR in order for host to assign PCI addr space.
 *
 *   Invoke to configure the BAR of the endpoint device.
 *
 *   epc    - The EPC device on which BAR has to be configured
 *   funcno - The physical endpoint function number in the EPC device
 *   bar    - The struct pcie_epfbar_s that contains the BAR information
 *
 * Returned Value:
 *    Return 0 if success, negative if failed
 */
int pcie_epc_set_bar(const struct device *dev, uint8_t funcno, struct pcie_epf_bar_s *bar);

/**
 *   Write standard configuration header.
 *
 * Invoke to write the configuration header to the endpoint controller.
 * Every endpoint controller will have a dedicated location to which the
 * standard configuration header would be written. The callback function
 * should write the header fields to this dedicated location.
 *
 *   epc     - The EPC device to which the configuration header should be
 * written
 *   funcno  - The physical endpoint function number in the EPC device
 *   header  - Standard configuration header fields
 *
 * Returned Value:
 *    Return 0 if success, negative if failed
 */
int pcie_epc_write_header(const struct device *dev, uint8_t funcno,
			  struct pcie_epf_header_s *header);

/**
 * Name: pcie_epc_add_epf
 *
 * Description:
 *   This function is used to bind PCI endpoint function to an endpoint
 * controller.
 *
 *   A PCI endpoint device can have one or more functions In the case of
 * PCIe,the specification allows up to 8 PCIe endpoint functions Invoke
 * pcie_epc_add_epf() to add a PCI endpoint function to an endpoint
 * controller.
 *
 * Input Parameters:
 *   epc - The EPC device to which the endpoint function should be added
 *   epf - The endpoint function to be added
 *
 * Returned Value:
 *   Return 0 if success, negative if failed
 */
int pcie_epc_add_epf(const struct device *dev, struct pcie_epf_device_s *epf);

/**
 * Name: pcie_epc_remove_epf
 *
 * Description:
 *   This function is used to remove PCI endpoint function from endpoint
 * controller.
 *
 *   Invoke to remove PCI endpoint function from the endpoint controller.
 *
 * Input Parameters:
 *   epc - The EPC device from which the endpoint function should be removed
 *   epf - The endpoint function to be removed
 *
 * Returned Value:
 *   None
 */
void pcie_epc_remove_epf(const struct device *dev, struct pcie_epf_device_s *epf);

/**
 *   Notify the EPF device that EPC device has established a connection with
 * the Root Complex.
 *
 * Invoke to Notify the EPF device that the EPC device has established a
 * connection with the Root Complex.
 *
 * @param epc - The EPC device which has established link with the host
 */
void pcie_epc_linkup(const struct device *dev);

/**
 * Notify the EPF device that EPC device has dropped the connection with
 * the Root Complex.
 *
 *   Invoke to Notify the EPF device that the EPC device has dropped the
 * connection with the Root Complex.
 *
 * @param epc - The EPC device which has dropped the link with the host
 */
void pcie_epc_linkdown(const struct device *dev);

/**
 *   Notify the EPF device that EPC device's core initialization is
 * completed.
 *
 *   Invoke to Notify the EPF device that the EPC device's initialization
 * is completed.
 *
 * @param epc - The EPC device whose core initialization is completed
 */
void pcie_epc_init_notify(const struct device *dev);

/**
 *   Notify the EPF device that the EPC device has received the BME event
 * from the Root complex.
 *
 *   Invoke to Notify the EPF device that the EPC device has received the Bus
 * Master Enable (BME) event from the Root complex.
 *
 * @param epc - The EPC device that received the BME event
 */
void pcie_epc_bme_notify(const struct device *dev);

/**
 * Name: pcie_epc_create
 *
 * Description:
 *   This function is used to destroy the EPC device.
 *
 *   Invoke to create a new EPC device and add it to pci_epc class.
 *
 * Input Parameters:
 *   name        - EPC name strings
 *   priv        - The epc priv data
 *   dma_addr    - Used for inbound address
 *   dma_len     - The dma memory len
 *   ops         - Function pointers for performing EPC operations
 *
 * Returned Value:
 *   Return struct pcie_epc_ctrl_s * if success, NULL if failed.
 *
 */
struct pcie_epc_ctrl_s *pcie_epc_create(const char *name, void *priv, void *dma_addr,
					size_t dma_len, const struct pcie_epc_ops_s *ops);

/**
 * Name: pcie_epc_mem_multi_init
 *
 * Description:
 *   This function is used to initialize the pcie_epc_mem_s structure.
 *
 *   Invoke to initialize the pcie_epc_mem_s structure used by the
 * endpoint functions to allocate mapped PCI address.
 *
 * Input Parameters:
 *   epc         - The EPC device that invoked pcie_epc_mem_init
 *   windows     - Pointer to windows supported by the device
 *   num_windows - Number of windows device supports
 *
 * Returned Value:
 *   0 if success, negative if failed
 *
 */
int pcie_epc_mem_multi_init(const struct device *dev, const struct pcie_epc_mem_window_s *windows,
			    unsigned int num_windows);

/****************************************************************************
 * Name: pcie_epc_mem_init
 *
 * Description:
 *   This function is used to initialize the PCI endpoint controller memory
 * space.
 *
 * Input Parameters:
 *   epc       - PCI EPC device
 *   virt      - The virtual addr
 *   phys      - The physical base address of the PCI address window
 *   size      - The PCI window size
 *   page_size - Size of each window page
 *
 * Returned Value:
 *   0 if success, negative if failed
 *
 */
int pcie_epc_mem_init(const struct device *dev, void *virt, uintptr_t phys,
		     size_t size, size_t page_size);

/**
 *   This function is used to cleanup the pcie_epc_mem_s structure.
 * Invoke to cleanup the pcie_epc_mem_s structure allocated in
 * pcie_epc_mem_init().
 *
 * @param epc  - The EPC device that invoked pcie_epc_mem_exit
 */
void pcie_epc_mem_exit(const struct device *dev);

/**
 *   Allocate memory address from EPC addr space
 *
 *   Invoke to allocate memory address from the EPC address space. This
 * is usually done to map the remote RC address into the local system.
 *
 * @param epc   - The EPC device on which memory has to be allocated
 * @param phys  - The Physical addr
 * @param size  - The size of the address space that has to be allocated
 *
 * @return The memory address alloced if success, NULL if failed
 */
void *pcie_epc_mem_alloc_addr(const struct device *dev, uintptr_t *phys, size_t size);

/**
 *   Free the allocated memory address.
 *
 *   Invoke to free the memory allocated using pcie_epc_mem_alloc_addr.
 *
 * @param epc       - The EPC device on which memory was allocated
 * @param phys_addr - The allocated physical address
 * @param size      - The size of the allocated address space
 */
void pcie_epc_mem_free_addr(const struct device *dev, uintptr_t phys_addr, size_t size);

/**
 *   This function is used to create a new endpoint controller (EPC) device.
 *   Invoke to destroy the PCI EPC device.
 *
 * @param epc  - The EPC device that has to be destroyed
 * @param size - The dma memory size
 *
 * @return  The point of dma memory if success, NULL if failed
 */
void *pcie_epc_dma_alloc(const struct device *dev, size_t size);

/**
 *   This function is used to create a new endpoint controller (EPC) device.
 *   Invoke to destroy the PCI EPC device.
 *
 * @param epc       - The EPC device that has to be destroyed
 * @param alignment - Alignment size
 * @param size      - The dma memory size
 *
 * @return  The point of dma memory if success, NULL if failed
 */
void *pcie_epc_dma_memalign(const struct device *dev, size_t alignment, size_t size);

/**
 *   This function is used to create a new endpoint controller (EPC) device.
 *   Invoke to destroy the PCI EPC device.
 *
 * @param epc       - The EPC device that has to be destroyed
 * @param mem       - The dma memory need ed to be free
 */
void pcie_epc_dma_free(const struct device *dev, void *mem);

#endif /* __INCLUDE_NUTTX_PCI_PCIE_EPC_H */
