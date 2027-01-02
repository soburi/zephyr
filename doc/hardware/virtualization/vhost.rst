.. _vhost:

VHost (VIRTIO backend)
######################

Overview
********

VHost is the device-side counterpart of :ref:`VIRTIO <virtio>`: it lets a Zephyr application act
as a VIRTIO device serving a driver in a guest virtual machine or on another processor.

A **VHost controller** handles transport-specific operations through the API declared in
:zephyr_file:`include/zephyr/drivers/vhost.h`. Controllers support Xen MMIO, Xen PCI, Linux
remoteproc and USB. A **backend** implements the device logic on top of the controller,
optionally using the vringh helper declared in
:zephyr_file:`include/zephyr/drivers/vhost/vringh.h` to process split virtqueues.

Only split virtqueues are supported; packed virtqueues, indirect descriptors and
``VIRTIO_RING_F_EVENT_IDX`` are not.

.. _vhost-remoteproc:

Remoteproc
**********

Linux remoteproc loads the Zephyr ELF and discovers VIRTIO devices in its
``.resource_table`` section. Enable :kconfig:option:`CONFIG_VHOST`,
:kconfig:option:`CONFIG_IPM`, :kconfig:option:`CONFIG_OPENAMP` with device support and
:kconfig:option:`CONFIG_OPENAMP_RSC_TABLE`.

Define one :dtcompatible:`zephyr,remoteproc` controller per firmware. It owns the IPM
callback and the shared payload window. Set ``remoteproc`` on each
:dtcompatible:`zephyr,vhost-remoteproc` node to reference this controller. Each device
supplies its own device ID, queue size, vring region and optional features and configuration.
Reserve a separate region for each ring.

OpenAMP generates one ``RSC_VDEV`` entry with one split queue for each enabled VHost node.
Assign consecutive ``vdev-index`` values starting at zero. The index orders the entries
even when devices have the same ID. A single device can use the default index of zero.
The firmware must have writable access to the live table. For fixed placement, select
the shared region with ``zephyr,ipc_rsc_table`` and enable
:kconfig:option:`CONFIG_OPENAMP_LINK_RSC_TABLE`.

The controller polls for ``DRIVER_OK``, validates the host-assigned vring and delivers
kicks on the system workqueue. The controller sends IPM notifications using the vring's
``notifyid`` and by default expects that ID on reception. Set ``ipm-rx-id`` when the IPM
callback reports a different ID, such as the receiving CPU on the MPS2 AN521.
In that case, each incoming notification wakes all active queues on the controller.
The controller retries busy IPM notifications on the system workqueue. It stops serving
the queue when it observes a reset or a change to the ring configuration.
Stop the firmware before reclaiming shared memory or rebinding the host driver. Polling
can miss a short reset and cannot revoke buffers already in use. Restart the firmware
to initialize a new queue. The backend requires direct memory access without an MMU.

The platform must provide coherent or uncached shared memory. The controller maps the
vring device address relative to ``vring-device-address`` into ``vring-region`` and maps
descriptor DMA addresses relative to ``buffer-dma-address`` into ``buffer-region``.
Both bases default to the corresponding local address. The host must place each entire
payload in the shared buffer window.

:kconfig:option:`CONFIG_VHOST_VRINGH_OPENAMP` selects the OpenAMP virtqueue adapter for
the remoteproc queue. The adapter handles available entries, used entries and notification
suppression. Both implementations share vringh descriptor validation and controller
buffer mapping. Disable the option to use the native split ring implementation.
The :zephyr:code-sample:`vhost` sample uses the same RNG backend with either implementation.

.. _vhost-msg:

Virtio Over Messages
********************

The message layer handles device identification, feature negotiation, status transitions
and setup of one split virtqueue. It validates ``EVENT_AVAIL`` before delivering a kick
and generates ``EVENT_USED`` on notification. Zephyr defines the wire format in
:zephyr_file:`drivers/vhost/virtio_msg.h`. The Linux sample driver maintains
its own definitions in :zephyr_file:`samples/subsys/usb/virtio_msg/linux/virtio_msg.h`.

A transport selects :kconfig:option:`CONFIG_VHOST_MSG` and supplies the device IDs,
queue size and callbacks in :zephyr_file:`drivers/vhost/vhost_msg.h`. It provides the
ring and buffer mappings through the VHost API. A transport that mirrors the ring
can import the records following an available event before the backend runs.
The transport sends the used event with any corresponding completion data.

.. _vhost-usb:

USB binding
===========

The experimental USB controller mirrors a split virtqueue between a full-speed USB
device and a host without shared memory. The :zephyr:code-sample:`virtio-msg-usb`
sample includes a Linux transport for the VIRTIO entropy device.

Enable :kconfig:option:`CONFIG_VHOST`, :kconfig:option:`CONFIG_USB_DEVICE_STACK_NEXT`
and :kconfig:option:`CONFIG_USBD_MAX_SPEED_FULL`. Define one :dtcompatible:`zephyr,vhost-usb`
node with the Virtio device and vendor IDs and set ``queue-size-max`` to eight.
:kconfig:option:`CONFIG_VHOST_MSG_USB` provides the ``virtio_msg`` USB class. Register the
class in the full-speed configuration and call :c:func:`vhost_register_virtq_ready_cb`
before enabling USB.

When the host sets ``DRIVER_OK``, initialize the queue with :c:func:`vringh_init_device`.
Each kick delivers one chain of device-writable buffers totaling at most 128 bytes.
The buffers refer to the outgoing USB record and are valid only during the kick.
Call :c:func:`vringh_complete` and :c:func:`vringh_notify` before returning from the
callback. A missing completion or notification sets ``DEVICE_NEEDS_RESET``.
A host reset or USB disconnect clears the queue and its kick callback. The controller
keeps the backend's queue-ready callback for the next negotiation.

API Reference
*************

.. doxygengroup:: vhost_apis
.. doxygengroup:: vringh_apis
