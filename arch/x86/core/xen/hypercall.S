/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#include <xen/public/elfnote.h>
#include <xen/public/errno.h>
#include <xen/public/xen.h>

#include <zephyr/toolchain.h>
#include <zephyr/linker/sections.h>

	/* Xen enters Zephyr's existing 32-bit protected-mode entry point. */
	.pushsection .note.Xen, "a", @note
	.balign 4
	.long 4, 4, XEN_ELFNOTE_PHYS32_ENTRY
	.asciz "Xen"
	.long __start32
	.popsection

	/* Xen populates this page through its hypercall MSR. */
	.section .text.xen_hypercall_page, "ax"
	.balign 4096
	.globl z_xen_hypercall_page
z_xen_hypercall_page:
	.space 4096

/* SysV and Xen use the same registers for the first three arguments. */
#define HYPERCALL(name)								\
	GTEXT(HYPERVISOR_##name);						\
	SECTION_FUNC(TEXT, HYPERVISOR_##name)					\
	cmpb $0, z_xen_hypercall_ready(%rip);					\
	je 1f;									\
	jmp z_xen_hypercall_page + (__HYPERVISOR_##name * 32);			\
1:	movl $-XEN_ENOSYS, %eax;							\
	ret

HYPERCALL(console_io)
HYPERCALL(grant_table_op)
HYPERCALL(sched_op)
HYPERCALL(event_channel_op)
HYPERCALL(hvm_op)
HYPERCALL(memory_op)
HYPERCALL(dm_op)
HYPERCALL(xen_version)
HYPERCALL(vcpu_op)
HYPERCALL(xsm_op)
