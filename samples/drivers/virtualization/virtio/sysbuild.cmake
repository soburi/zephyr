# SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
# SPDX-License-Identifier: Apache-2.0

set(vhost_remote_CONF_FILE "${APP_DIR}/../vhost/remoteproc.conf" CACHE INTERNAL "")
ExternalZephyrProject_Add(
  APPLICATION vhost_remote
  SOURCE_DIR ${APP_DIR}/../vhost
  BOARD ${SB_CONFIG_VIRTIO_REMOTE_BOARD}
)
set_config_bool(vhost_remote CONFIG_OPENAMP_LINK_RSC_TABLE y)
# QEMU loads the ELF directly. A flat binary would span the gap between flash and SRAM.
set_config_bool(vhost_remote CONFIG_BUILD_OUTPUT_BIN n)
add_dependencies(${DEFAULT_IMAGE} vhost_remote)
sysbuild_add_dependencies(CONFIGURE ${DEFAULT_IMAGE} vhost_remote)
