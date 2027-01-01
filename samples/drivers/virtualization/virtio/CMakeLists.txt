# SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
set(REMOTE_ZEPHYR_DIR ${CMAKE_CURRENT_BINARY_DIR}/../vhost_remote/zephyr)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(virtio_remoteproc)

target_sources(app PRIVATE src/main.c)
target_sources_ifdef(CONFIG_BOARD_MPS2_AN521_CPU0 app PRIVATE boards/mps2_an521_cpu0.c)
