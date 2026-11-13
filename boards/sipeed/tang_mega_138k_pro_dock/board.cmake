# SPDX-FileCopyrightText: Copyright (c) 2026 TOKITA Hiroshi
# SPDX-License-Identifier: Apache-2.0

if(CONFIG_XIP)
  if(DEFINED ENV{TANG_MEGA_138K_PRO_DOCK_FLASH_OFFSET})
    set(BOARD_FLASH_FIRMWARE_OFFSET "$ENV{TANG_MEGA_138K_PRO_DOCK_FLASH_OFFSET}")
  else()
    set(BOARD_FLASH_FIRMWARE_OFFSET 0x600000)
  endif()
  math(EXPR BOARD_FLASH_FIRMWARE_OFFSET_VALUE "${BOARD_FLASH_FIRMWARE_OFFSET}"
    OUTPUT_FORMAT HEXADECIMAL
  )

  if(CONFIG_FLASH_USES_MAPPED_PARTITION)
    dt_chosen(code_partition_path PROPERTY "zephyr,code-partition")
    dt_reg_addr(code_partition_addr PATH "${code_partition_path}")
    dt_chosen(flash_path PROPERTY "zephyr,flash")
    dt_reg_addr(flash_addr PATH "${flash_path}")
    math(EXPR flash_offset
      "${BOARD_FLASH_FIRMWARE_OFFSET_VALUE} + ${code_partition_addr} - ${flash_addr}"
      OUTPUT_FORMAT HEXADECIMAL
    )
  elseif(CONFIG_FLASH_LOAD_OFFSET)
    math(EXPR flash_offset "${BOARD_FLASH_FIRMWARE_OFFSET_VALUE} + ${CONFIG_FLASH_LOAD_OFFSET}"
      OUTPUT_FORMAT HEXADECIMAL
    )
  else()
    set(flash_offset ${BOARD_FLASH_FIRMWARE_OFFSET_VALUE})
  endif()

  board_runner_args(openfpgaloader
    --board tangmega138k
    --external-flash
    --offset=${flash_offset}
    --verify
  )

  include(${ZEPHYR_BASE}/boards/common/openfpgaloader.board.cmake)
  board_runner_args(openocd --no-load)
else()
  # Non-XIP images are loaded directly into RAM by OpenOCD.
  set(OPENOCD_USE_LOAD_IMAGE YES)
  board_runner_args(openocd --file-type=elf)
endif()

include(${ZEPHYR_BASE}/boards/common/openocd.board.cmake)
