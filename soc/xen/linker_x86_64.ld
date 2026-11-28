/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

/* Leave space below locore for PVH loaders that put boot data in low RAM. */
#define LOCORE_BASE 0x2000

#include <zephyr/arch/x86/memory.ld>
#include <zephyr/arch/x86/intel64/linker.ld>
