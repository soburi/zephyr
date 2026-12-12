..
   SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
   SPDX-License-Identifier: Apache-2.0

.. zephyr:board:: xenvm_x86_64

Overview
********

This board runs Zephyr as a 64-bit Xen PVH guest (DomU) with one vCPU and
16 MiB of RAM. It boots directly from the ELF image using the Xen PVH boot ABI.
It uses the virtual local APIC for the system timer and Xen event channels for
notifications, including the paravirtual console.

Hardware
********

.. zephyr:board-supported-hw::

Building and Running
********************

In the Zephyr west workspace, build the :zephyr:code-sample:`synchronization`
sample:

.. code-block:: console

   west build -b xenvm_x86_64 samples/synchronization

Copy ``build/zephyr/zephyr.elf`` to the Xen host. Create a file named
``zephyr.cfg`` on the host and set ``kernel`` to the path of that ELF file:

.. code-block:: ini

   name = "zephyr"
   type = "pvh"
   kernel = "/path/to/zephyr.elf"
   vcpus = 1
   memory = 16

The board reserves guest physical addresses 0x02000000 through 0x02003fff for
grant table frames and 0x02004000 through 0x02103fff for foreign page mappings.
Keep both ranges outside guest RAM and device mappings when changing the domain
configuration.

From Xen Dom0, create the guest and attach to its paravirtual console:

.. code-block:: console

   xl create zephyr.cfg
   xl console -t pv zephyr

The sample prints alternating greetings from ``thread_a`` and ``thread_b``.
Press :kbd:`Ctrl+]` to detach from the console.

See the `Xen PVH boot ABI`_ and `xl.cfg manual`_ for details on direct guest boot.

.. _Xen PVH boot ABI: https://xenbits.xen.org/docs/4.16-testing/misc/pvh.html
.. _xl.cfg manual: https://xenbits.xen.org/docs/unstable/man/xl.cfg.5.html
