.. SPDX-FileCopyrightText: Copyright The Zephyr Project Contributors
.. SPDX-License-Identifier: Apache-2.0

.. zephyr:code-sample:: virtio-msg-usb
   :name: Virtio messages over USB
   :relevant-api: vhost_apis vringh_apis usbd_api

   Supply a Linux virtio-rng frontend from a Zephyr USB device without shared memory.

Overview
********

The sample pairs a full-speed USB device with the out-of-tree Linux transport in
``linux/``. The transport registers one Virtio device with Linux. The standard
``virtio_rng`` driver supplies the frontend. Zephyr fills the writable buffers using
:c:func:`sys_csrand_get`.

This experimental binding implements the RNG subset of the
`Virtio Over Messages proposal`_. It implements its own ``virtio_config_ops`` so that
it can run on a kernel without the proposed virtio-msg core. The USB interface and
mirror records in :zephyr_file:`drivers/vhost/virtio_msg_usb.h` are specific to this
prototype.

The :ref:`message layer <vhost-msg>` handles negotiation and queue notifications.
The :ref:`USB binding <vhost-usb>` mirrors the ring and transfers the records over USB.
The sample registers a queue-ready callback before enabling USB.
Each time the queue becomes ready, the callback initializes vringh. On each kick,
the RNG backend fills the writable buffers, completes the chain and notifies the host.

.. warning::

   Use an isolated test host and a trusted development board. Linux can select a new
   hardware RNG automatically and consume its output. USB identification and the
   protocol checks do not authenticate the entropy source.

Build and run
*************

Use the nRF52840 DK and a Linux x86-64 host with a matching kernel build tree.
The module targets the Linux 7.0 kernel API. Enable USB, Virtio, modules and
``CONFIG_HW_RANDOM_VIRTIO`` in Linux. The transport assumes the direct physical addresses
of the stock RNG driver's kernel buffers. It rejects Xen guests and does not support
DMA remapping, high memory, or other device types.

From the Zephyr repository root, build and flash the board through its debugger.

.. code-block:: console

   west build -b nrf52840dk/nrf52840 -d build/vmu samples/subsys/usb/virtio_msg
   west flash -d build/vmu

On the Linux test host, build and load the transport. The ``linux/`` directory
contains the module and its own protocol headers. You can copy this directory
to the host independently of the Zephyr tree. Use the same protocol revision
on both sides.

.. code-block:: console

   cd samples/subsys/usb/virtio_msg
   make -C /lib/modules/$(uname -r)/build M="$PWD/linux" W=1 modules
   sudo modprobe virtio_rng
   sudo insmod linux/virtio_msg_usb.ko

Skip ``modprobe`` if the frontend is built in. Connect the DK's **nRF USB** port to the
test host. The sample uses the experimental USB ID ``2fe3:ff01`` and interface class,
subclass and protocol ``ff:56:01``. Use assigned IDs for deployment.

.. code-block:: console

   lsusb -d 2fe3:ff01
   ls -l /sys/bus/usb/drivers/virtio_msg_usb/
   cat /sys/class/misc/hw_random/rng_available
   cat /sys/class/misc/hw_random/rng_current

On a host without another hardware RNG, expect ``virtio_rng.0`` as the current source.
Check that the new device is selected before reading. If several sources are present,
use a test VM with only this device to avoid reading from the wrong RNG.

.. code-block:: console

   sudo timeout 10 dd if=/dev/hwrng bs=64 count=128 iflag=fullblock | wc -c

Expect 8192 bytes. Unplug and reconnect the nRF USB cable and repeat the read.
Remove the module after the test.

.. code-block:: console

   sudo rmmod virtio_msg_usb
   make -C /lib/modules/$(uname -r)/build M="$PWD/linux" clean

USB binding
***********

* One USB interface represents device number zero. Protocol 1 fixes the transport
  revision at 1, uses the baseline profile and a maximum control message size of
  52 bytes. Enumeration starts with ``GET_DEVICE_INFO``.
* Each control exchange uses a vendor interface request on EP0. Send the complete
  little-endian message with request 1 (OUT), then read the exact response size
  with request 2 (IN). The host serializes exchanges and checks the response token.
* The device offers only ``VIRTIO_F_VERSION_1``. Both sides keep one eight-entry
  split queue. ``SET_VQUEUE`` uses bus-local identifiers 0x1000, 0x2000 and 0x3000
  for the descriptor table, available ring and used ring. The host verifies the
  configuration with ``GET_VQUEUE``.
* A kick sends an 84-byte bulk OUT record. The first 16 bytes encode ``EVENT_AVAIL``.
  The record then holds the new 16-bit index, head and eight descriptor slots.
  Only the published chain has populated slots. Each slot carries length, flags
  and next index. Zephyr validates the chain before publishing it locally.
* A 148-byte bulk IN record starts with a 12-byte ``EVENT_USED``, followed by index,
  head, used length and 128 bytes of zero-padded storage. The mirror bytes are
  outside the event's ``msg_size``. The host validates the completion, scatters the
  result using its local descriptors and publishes the used index before checking
  interrupt suppression. No host pointer crosses USB.
* One chain of up to 128 writable bytes is in flight. Both URBs are preallocated.
  The host posts IN before OUT and drains further available entries on completion.
  Device-side notification suppression stays off. Only the control path waits for
  USB on the host. The Zephyr USB thread can wait for hardware entropy.
* Malformed completions, bulk errors and a three-second transfer timeout trigger
  USB reset. Disconnect stops both URBs and unregisters the Virtio device.
  Reconnection starts a new queue. Outstanding requests are discarded.

The prototype omits dynamic bus enumeration, device configuration events, packed
rings, indirect descriptors, event indices, and device-readable buffers.

Testing without hardware
************************

From the Zephyr repository root, run the controller tests on the native simulator.

.. code-block:: console

   west twister -p native_sim/native/64 -T tests/drivers/vhost/msg -T tests/drivers/vhost/usb

The message test exercises a four-entry queue without USB or mirror records.
The USB ring test covers feature rejection, malformed chains, duplicate submissions and
16-bit index wraparound. The virtual USB host enumerates the device, negotiates the
queue over EP0 and checks the bulk response for a two-buffer chain. It then resets
the Virtio device and repeats the transfer. These tests use a deterministic backend
and run without the Linux module.

.. _Virtio Over Messages proposal: https://lists.linaro.org/archives/list/virtio-msg@lists.linaro.org/thread/Y2XUTDV2T3KUG5IAYHJSAAGWAM4C6EDF/
