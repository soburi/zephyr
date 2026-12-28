/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT eswin_eic7700_pwm

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/pwm.h>
#include <zephyr/sys/sys_io.h>

#define TIMER_STRIDE 0x14U
#define LOAD_LOW(n)  ((n) * TIMER_STRIDE)
#define CONTROL(n)   (LOAD_LOW(n) + 0x08U)
#define LOAD_HIGH(n) (0xb0U + (n) * 4U)

#define CTRL_ENABLE       BIT(0)
#define CTRL_USER_DEFINED BIT(1)
#define CTRL_MASK_IRQ     BIT(2)
#define CTRL_PWM          BIT(3)
#define CTRL_FULL_RANGE   BIT(4)

#define COUNTER_BIT(node) | BIT((DT_REG_ADDR(node) - DT_REG_ADDR(DT_PARENT(node))) / TIMER_STRIDE)
#define COUNTER_MASK      (0U DT_INST_FOREACH_CHILD_STATUS_OKAY(0, COUNTER_BIT))

static int eswin_set_cycles(const struct device *dev, uint32_t channel, uint32_t period,
			    uint32_t pulse, pwm_flags_t flags)
{
	const uintptr_t base = DT_INST_REG_ADDR(0);
	uint32_t high;

	ARG_UNUSED(dev);

	if (channel >= 3U || pulse > period) {
		return -EINVAL;
	}
	if ((COUNTER_MASK & BIT(channel)) != 0U) {
		return -EBUSY;
	}
	if ((flags & ~PWM_POLARITY_MASK) != 0U) {
		return -ENOTSUP;
	}

	high = (flags & PWM_POLARITY_INVERTED) != 0U ? period - pulse : pulse;
	sys_write32(CTRL_MASK_IRQ, base + CONTROL(channel));
	if (period == 0U) {
		return 0;
	}

	/* Full-range mode counts exact cycles and permits either phase to be zero. */
	sys_write32(period - high, base + LOAD_LOW(channel));
	sys_write32(high, base + LOAD_HIGH(channel));
	sys_write32(CTRL_ENABLE | CTRL_USER_DEFINED | CTRL_MASK_IRQ | CTRL_PWM | CTRL_FULL_RANGE,
		    base + CONTROL(channel));
	return 0;
}

static int eswin_get_cycles_per_sec(const struct device *dev, uint32_t channel, uint64_t *cycles)
{
	ARG_UNUSED(dev);

	if (channel >= 3U) {
		return -EINVAL;
	}

	*cycles = DT_INST_PROP(0, clock_frequency);
	return 0;
}

static DEVICE_API(pwm, eswin_api) = {
	.set_cycles = eswin_set_cycles,
	.get_cycles_per_sec = eswin_get_cycles_per_sec,
};

DEVICE_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_PWM_INIT_PRIORITY, &eswin_api);
