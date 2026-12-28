/*
 * SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT eswin_eic7700_qos_eth

#include <zephyr/device.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>

#include "eth_dwmac_priv.h"

BUILD_ASSERT(!IS_ENABLED(CONFIG_MMU), "EIC7700 GMAC requires identity-mapped DMA buffers");
DWMAC_ASSERT_BUFFER_ALIGNMENT(64);

struct eswin_mac_config {
	struct dwmac_config common;
	struct net_eth_mac_config mac;
	void (*connect_irq)(void);
};

int dwmac_bus_init(const struct device *dev)
{
	/* Firmware leaves the HSP bus and RGMII clocks running. */
	ARG_UNUSED(dev);
	return 0;
}

int dwmac_platform_init(const struct device *dev)
{
	const struct eswin_mac_config *cfg = dev->config;
	struct dwmac_priv *priv = dev->data;
	int ret;

	ret = net_eth_mac_load(&cfg->mac, priv->mac_addr);
	if (ret != 0) {
		return ret;
	}

	DWMAC_REG_WRITE(MAC_CONF, MAC_CONF_DM);
	DWMAC_REG_WRITE(DMA_SYSBUS_MODE, DMA_SYSBUS_MODE_AAL | DMA_SYSBUS_MODE_FB |
						 DMA_SYSBUS_MODE_BLEN16 | DMA_SYSBUS_MODE_BLEN8 |
						 DMA_SYSBUS_MODE_BLEN4 |
						 FIELD_PREP(DMA_SYSBUS_MODE_RD_OSR_LMT, 2U) |
						 FIELD_PREP(DMA_SYSBUS_MODE_WR_OSR_LMT, 2U));
	cfg->connect_irq();
	return 0;
}

#define ESWIN_MAC_DEFINE(n)                                                                        \
	static struct dwmac_dma_desc __aligned(64) eswin_tx_##n[NB_TX_DESCS];                      \
	static struct dwmac_dma_desc __aligned(64) eswin_rx_##n[NB_RX_DESCS];                      \
	static struct dwmac_priv eswin_priv_##n = {                                                \
		.tx_descs = eswin_tx_##n,                                                          \
		.rx_descs = eswin_rx_##n,                                                          \
	};                                                                                         \
	static void eswin_connect_##n(void)                                                        \
	{                                                                                          \
		IRQ_CONNECT(DT_INST_IRQN(n), DT_INST_IRQ(n, priority), dwmac_isr,                  \
			    DEVICE_DT_INST_GET(n), 0);                                             \
		irq_enable(DT_INST_IRQN(n));                                                       \
	}                                                                                          \
	static const struct eswin_mac_config eswin_config_##n = {                                  \
		.common =                                                                          \
			{                                                                          \
				DEVICE_MMIO_ROM_INIT(DT_DRV_INST(n)),                              \
				.phy_dev = DEVICE_DT_GET(DT_INST_PHANDLE(n, phy_handle)),          \
			},                                                                         \
		.mac = NET_ETH_MAC_DT_INST_CONFIG_INIT(n),                                         \
		.connect_irq = eswin_connect_##n,                                                  \
	};                                                                                         \
	ETH_NET_DEVICE_DT_INST_DEFINE(n, dwmac_probe, NULL, &eswin_priv_##n, &eswin_config_##n,    \
				      CONFIG_ETH_INIT_PRIORITY, &dwmac_api, NET_ETH_MTU);

DT_INST_FOREACH_STATUS_OKAY(ESWIN_MAC_DEFINE)
