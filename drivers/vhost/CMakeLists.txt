# SPDX-FileCopyrightText: Copyright (c) 2025 TOKITA Hiroshi
# SPDX-License-Identifier: Apache-2.0

zephyr_library()

zephyr_library_sources_ifdef(CONFIG_VHOST vringh.c)
zephyr_library_sources_ifdef(CONFIG_VHOST_MSG vhost_msg.c)
zephyr_library_sources_ifdef(CONFIG_VHOST_MSG_USB vhost_msg_usb.c)
zephyr_library_sources_ifdef(CONFIG_VHOST_REMOTEPROC vhost_remoteproc.c)
zephyr_library_sources_ifdef(CONFIG_VHOST_VRINGH_OPENAMP vringh_openamp.c)
zephyr_library_sources_ifdef(CONFIG_VHOST_XEN vhost_xen_common.c)
zephyr_library_sources_ifdef(CONFIG_VHOST_XEN_MMIO vhost_xen_mmio.c)
zephyr_library_sources_ifdef(CONFIG_VHOST_XEN_PCI vhost_xen_pci.c)
