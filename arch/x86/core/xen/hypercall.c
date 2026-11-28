/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <cpuid.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <xen/public/arch-x86/cpuid.h>

#include <zephyr/arch/x86/msr.h>
#include <zephyr/init.h>
#include <zephyr/kernel/mm.h>

extern const uint8_t z_xen_hypercall_page[];
bool z_xen_hypercall_ready;

static int xen_hypercall_init(void)
{
	uint32_t eax, ebx, ecx, edx;

	for (uint32_t base = XEN_CPUID_FIRST_LEAF; base < XEN_CPUID_FIRST_LEAF + 0x10000U;
	     base += 0x100U) {
		__cpuid(base, eax, ebx, ecx, edx);

		if (ebx == XEN_CPUID_SIGNATURE_EBX && ecx == XEN_CPUID_SIGNATURE_ECX &&
		    edx == XEN_CPUID_SIGNATURE_EDX && eax >= base + 2U) {
			__cpuid(base + 2U, eax, ebx, ecx, edx);
			if (eax == 0U) {
				return -ENODEV;
			}

			z_x86_msr_write(ebx, K_MEM_PHYS_ADDR((uintptr_t)z_xen_hypercall_page));
			z_xen_hypercall_ready = true;
			return 0;
		}
	}

	return -ENODEV;
}

SYS_INIT(xen_hypercall_init, EARLY, 0);
