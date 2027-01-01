.. zephyr:code-sample:: virtio-remoteproc
   :name: VirtIO remoteproc entropy driver

   Read entropy from a Zephyr VHost backend over shared memory and IPM.

Overview
********

The application on CPU0 uses the VirtIO entropy driver. Sysbuild builds the
:zephyr:code-sample:`vhost` sample for CPU1 as a separate firmware image.
The transport attaches to a preloaded resource table. The board starts CPU1
after the drivers have configured both queues.

Dual Cortex-M33 test in QEMU
****************************

Use the MPS2 AN521 to test both ends with Zephyr. From the Zephyr repository root,
build the two images together and run them in a single QEMU instance.

.. code-block:: bash

   app=samples/drivers/virtualization/virtio
   west build --sysbuild -b mps2/an521/cpu0 -d build-an521 "$app"
   west build -d build-an521 --domain virtio -t run

QEMU loads both images.
CPU0 alternates 256-byte reads between two RNG devices, reading 4096 bytes from each.
The devices share the MHU and payload window and use queues of 16 and 8 descriptors.
Look for ``Zephyr remoteproc PASS: 4096 bytes per device (2 devices)``.
Exit QEMU with :kbd:`Ctrl+A` then :kbd:`X`.

The table occupies a 4 KiB page at 0x281f8000. The rings start at 0x281f9000 and 0x281fa000.
CPU1 maps CPU0 payload addresses starting at 0x38000000 through the SRAM alias at
0x28000000. MHU notifications use the destination CPU ID. CPU1 receives ID 1 and
sends ID 0.

Run both the OpenAMP and native queue implementations with Twister.

.. code-block:: bash

   west twister -p mps2/an521/cpu0 -T samples/drivers/virtualization/virtio -i
