.. SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
.. SPDX-License-Identifier: Apache-2.0

.. zephyr:board:: hifive_premier_p550

Overview
********

The SiFive HiFive Premier P550 uses the ESWIN EIC7700X SoC with four SiFive
Performance P550 RISC-V cores. Zephyr boots on hart 0 in supervisor mode.
It uses the OpenSBI TIME extension for the system timer, the PLIC for
external interrupts, and UART0 for the console.

Enable :kconfig:option:`CONFIG_SMP` to run on all four harts. The firmware
must provide the SBI Hart State Management and IPI extensions and leave
harts 1 through 3 available for Zephyr to start.

Peripherals
***********

The boot firmware must enable the peripheral clocks, release resets, and
configure the pin multiplexing for each device in use. The low-speed
peripherals and both always-on I2C controllers use a 200 MHz input clock.

* UART0 and UART2 use 115200 baud. UART0 is the shell and console.
* GPIO ports ``gpio0`` through ``gpio3`` cover lines 0-31, 32-63, 64-95,
  and 96-111, respectively. Pin numbers within each port start at zero.
  Only ``gpio0`` supports interrupts.
* I2C10 and I2C11 are the two always-on buses. Enable :kconfig:option:`CONFIG_EEPROM`
  to read the 256-byte board EEPROM at address 0x50 on I2C10. The EEPROM is
  read-only in Zephyr.
* Enable :kconfig:option:`CONFIG_SENSOR` for the PAC1934 at 0x10 and the INA226
  at 0x44 on I2C11. PAC1934 channels 1 through 4 monitor the SOM, SoC, CPU,
  and LPDDR rails, respectively.

UART1, UART3, UART4, I2C0 through I2C9, SPI0, SPI1, and the four watchdogs
(``wdt0`` through ``wdt3``) are disabled by default. Set ``current-speed``
when enabling another UART. Limit SPI devices to 50 MHz.

PWM and counters
================

Enable :kconfig:option:`CONFIG_COUNTER` to use the first 24 MHz counter in
each of ``timer0`` and ``timer3``. Each bank has one shared PLIC interrupt.
Leave the other counters in these banks inactive. The low-power CPU uses
``timer1`` and ``timer2``.

Enable :kconfig:option:`CONFIG_PWM` to use channels 0 through 2 of ``pwm0``.
The driver leaves the boot firmware's output unchanged until the application
sets a period and pulse width. Channel 0 is wired to the cooling fan.
Keep the fan running while testing the board.

The three timers in the PWM block are also available as counters
(``pwm_timer0`` through ``pwm_timer2``). For example, enable
:kconfig:option:`CONFIG_COUNTER` and add the following application overlay
to reserve channel 1 as a counter:

.. code-block:: devicetree

   &pwm_timer1 {
       status = "okay";
   };

A PWM request on a channel reserved by an enabled counter returns ``-EBUSY``.

DMA
===

The high-speed peripheral controller (``dma0``, 12 channels) and always-on
controller (``dma1``, 16 channels) are disabled by default. Firmware must
enable their clocks, release resets, and allow DMA access to the buffers
and descriptor rings. Use uncached memory unless cache maintenance is
available. Peripheral request routing is not configured by Zephyr.

For memory-to-memory transfers use channel 0 or 1. The maximum transfer
width is four bytes on ``dma0`` and eight bytes on ``dma1``.
Enable :kconfig:option:`CONFIG_DMA` and select the controller in an overlay:

.. code-block:: devicetree

   &dma0 {
       status = "okay";
   };

The DMA burst length test enables both controllers and exercises
channels 0 and 1 on each:

.. zephyr-app-commands::
   :zephyr-app: tests/drivers/dma/chan_blen_transfer
   :board: hifive_premier_p550
   :goals: build

SD and eMMC
===========

The ``emmc`` and ``sdio0`` controllers host the soldered eMMC and the
microSD slot. Their disk names are ``MMC`` and ``SD``. GPIO0 pin 13 detects
the microSD card. Enable :kconfig:option:`CONFIG_DISK_ACCESS`,
:kconfig:option:`CONFIG_DISK_DRIVER_MMC` and :kconfig:option:`CONFIG_DISK_DRIVER_SDMMC`
to use both disks. The controllers use programmed I/O with a maximum bus
frequency of 25 MHz. Firmware must set up the PHY, power rails, and 200 MHz
input clocks before booting Zephyr.

The ``sdio1`` controller connects to the Wi-Fi module and is disabled by
default. Enabling the host controller alone does not provide a Wi-Fi driver.

Ethernet
========

Both Ethernet ports are disabled by default. The MACs use non-coherent DMA.
Only enable them if firmware provides uncached, identity-mapped memory for
the DMA rings and network buffers, enables the Ethernet bus, and sets up
RGMII with a 125 MHz transmit clock. The PHY configuration advertises only
Gigabit full duplex because the driver cannot change that clock on link
speed changes.

For example, to enable the first port, use the following overlay with
:kconfig:option:`CONFIG_NETWORKING` and :kconfig:option:`CONFIG_ETH_DRIVER`:

.. code-block:: devicetree

   &gmac0 {
       status = "okay";
   };

   &mdio0 {
       status = "okay";
   };

   &phy0 {
       status = "okay";
   };

For the second port use ``gmac1``, ``mdio1``, and ``phy1``. Both ports use
random MAC addresses by default. Provide a random number source for the
network stack. For build tests only, :kconfig:option:`CONFIG_TEST_RANDOM_GENERATOR`
allows a non-secure generator.

Building and running
********************

.. zephyr-app-commands::
   :zephyr-app: samples/hello_world
   :board: hifive_premier_p550
   :goals: build

Use a boot chain that initializes DDR and UART0, starts U-Boot on hart 0
under OpenSBI, and leaves the UART input clock at 200 MHz. Zephyr uses
64 MiB of DDR starting at 0x80200000, leaving the first 2 MiB for OpenSBI.

Copy :file:`build/zephyr/zephyr.bin` to the root of a FAT partition.
Connect to the serial console at 115200 baud, 8 data bits, no parity, and
one stop bit. Interrupt U-Boot autoboot and load the image and the board
device tree. For example, with the image on MMC device 0, partition 1,
and the board DTB already loaded at ``fdt_addr_r`` outside the Zephyr
memory region, run:

.. code-block:: console

   => fatload mmc 0:1 0x80200000 zephyr.bin
   => booti 0x80200000 - ${fdt_addr_r}

The binary includes a RISC-V Image header for the U-Boot ``booti`` command.

References
**********

* `HiFive Premier P550 <https://www.sifive.com/development-platforms/hifive-premier-p550>`_
* `EIC7700X SoC manual <https://www.sifive.com/document-file/eic7700x-datasheet>`_
