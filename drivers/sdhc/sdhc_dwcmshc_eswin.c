/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT eswin_eic7700_dwcmshc

#include <zephyr/drivers/gpio.h>
#include <zephyr/irq.h>

#include "sdhc_dwcmshc.h"

struct eswin_mshc_config {
	struct gpio_dt_spec cd;
	uint32_t input_clock;
};

static int eswin_mshc_init(const struct device *dev)
{
	const struct eswin_mshc_config *cfg = sdhc_dwcmshc_get_config(dev)->platform_config;
	struct sdhc_dwcmshc_host *host = sdhc_dwcmshc_get_host(dev);

	host->max_clk = cfg->input_clock;
	/* The HSP DMA path is not coherent with cached DDR. */
	host->quirks |= DWCMSHC_QUIRK_BROKEN_ADMA2;

	if (cfg->cd.port == NULL) {
		return 0;
	}
	if (!gpio_is_ready_dt(&cfg->cd)) {
		return -ENODEV;
	}

	return gpio_pin_configure_dt(&cfg->cd, GPIO_INPUT);
}

static int eswin_mshc_cd(const struct device *dev)
{
	const struct eswin_mshc_config *cfg = sdhc_dwcmshc_get_config(dev)->platform_config;

	return gpio_pin_get_dt(&cfg->cd);
}

static DEVICE_API(sdhc, eswin_mshc_api) = {
	.reset = sdhc_dwcmshc_reset,
	.request = sdhc_dwcmshc_request,
	.set_io = sdhc_dwcmshc_set_io,
	.get_card_present = sdhc_dwcmshc_get_card_present,
	.card_busy = sdhc_dwcmshc_card_busy,
	.get_host_props = sdhc_dwcmshc_get_host_props,
};

#define ESWIN_MSHC_DEFINE(n)                                                                       \
	static void eswin_irq_##n(const struct device *dev)                                        \
	{                                                                                          \
		ARG_UNUSED(dev);                                                                   \
		IRQ_CONNECT(DT_INST_IRQN(n), DT_INST_IRQ(n, priority), sdhc_dwcmshc_isr,           \
			    DEVICE_DT_INST_GET(n), 0);                                             \
		irq_enable(DT_INST_IRQN(n));                                                       \
	}                                                                                          \
	static const struct eswin_mshc_config eswin_platform_##n = {                               \
		.cd = GPIO_DT_SPEC_INST_GET_OR(n, cd_gpios, {0}),                                  \
		.input_clock = DT_INST_PROP(n, clock_frequency),                                   \
	};                                                                                         \
	static const struct sdhc_dwcmshc_ops eswin_ops_##n = {                                     \
		.init = eswin_mshc_init,                                                           \
		.get_card_present = DT_INST_NODE_HAS_PROP(n, cd_gpios) ? eswin_mshc_cd : NULL,     \
	};                                                                                         \
	static const struct sdhc_dwcmshc_host_config eswin_config_##n = {                          \
		.standard = SDHC_STANDARD_COMMON_CONFIG_DT_INST_INIT(n, NULL),                     \
		.non_removable = DT_INST_PROP(n, non_removable),                                   \
		.ops = &eswin_ops_##n,                                                             \
		.platform_config = &eswin_platform_##n,                                            \
		.irq_config_func = eswin_irq_##n,                                                  \
	};                                                                                         \
	static struct sdhc_dwcmshc_host eswin_host_##n;                                            \
	DEVICE_DT_INST_DEFINE(n, sdhc_dwcmshc_init, NULL, &eswin_host_##n, &eswin_config_##n,      \
			      POST_KERNEL, CONFIG_SDHC_INIT_PRIORITY, &eswin_mshc_api);

DT_INST_FOREACH_STATUS_OKAY(ESWIN_MSHC_DEFINE)
