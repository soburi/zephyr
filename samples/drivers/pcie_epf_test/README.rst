.. zephyr:code-sample:: pcie-epf-test
   :name: PCI endpoint test function

   Expose a PCI endpoint test function to a Linux host through the QEMU EPC
   device.

Overview
********

This sample adds the PCI endpoint test function to the QEMU PCI endpoint
controller (EPC) device and starts the link. The endpoint function implements the
register interface expected by the Linux ``pci_endpoint_test`` host driver,
so Linux userspace can exercise read, write, copy and interrupt tests against
the Zephyr endpoint.

Prerequisites
*************

Use QEMU v11.1.3 with the EPC and EPF bridge patches from
`linux-epf-autotest`_. This patched build exposes ``qemu-epc`` as PCI device
``1b36:0015``. From a checkout of the linked revision, build it with the
following commands.

.. code-block:: console

   $ git submodule update --init qemu
   $ make qemu-system-x86_64

The patched binary is available at :file:`qemu/build/qemu-system-x86_64`.

The setup uses two QEMU instances: the endpoint instance runs this sample
with the ``qemu-epc`` device on its PCI bus, and the host instance runs
Linux with the ``epf-bridge`` device, which forwards the endpoint function
configured by this sample to the Linux PCI bus.

Building
********

.. zephyr-app-commands::
   :zephyr-app: samples/drivers/pcie_epf_test
   :board: qemu_x86_64
   :goals: build
   :compat: ignore

Running
*******

Run the built image with the patched QEMU and add the EPC device to the
machine, for example with ``-device qemu-epc``. The bridge supports one
endpoint function and uses INTx interrupts. On the host instance, use the
`Linux v6.18 pci_endpoint_test driver`_ and the userspace headers from that
release. Save the following program as :file:`epf-test.c`. It selects INTx
explicitly before testing BAR0 and running the transfers.

.. code-block:: c

   #include <fcntl.h>
   #include <stdio.h>
   #include <sys/ioctl.h>
   #include <unistd.h>
   #include <linux/pcitest.h>

   int main(void)
   {
       struct pci_endpoint_test_xfer_param param = { .size = 1024 };
       int fd = open("/dev/pci-endpoint-test.0", O_RDWR);

       if (fd < 0 || ioctl(fd, PCITEST_SET_IRQTYPE, PCITEST_IRQ_TYPE_INTX) < 0 ||
           ioctl(fd, PCITEST_BAR, 0) < 0 || ioctl(fd, PCITEST_WRITE, &param) < 0 ||
           ioctl(fd, PCITEST_READ, &param) < 0) {
           perror("PCI endpoint test");
           return 1;
       }

       close(fd);
       puts("BAR0, write and read tests passed");
       return 0;
   }

.. code-block:: console

   $ cc -o epf-test epf-test.c
   # modprobe pci_endpoint_test
   # ./epf-test
   BAR0, write and read tests passed

.. _Linux v6.18 pci_endpoint_test driver: https://github.com/torvalds/linux/blob/v6.18/drivers/misc/pci_endpoint_test.c
.. _linux-epf-autotest: https://github.com/soburi/linux-epf-autotest/tree/9bb589fdeb3d6ea7e6ee285d0aa6a5d25ba41f2c
