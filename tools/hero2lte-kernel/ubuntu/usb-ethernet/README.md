# Ubuntu dashboard over USB

The native Ubuntu BOOT image uses one USB configuration with CDC ACM for
`ttyGS0` and CDC NCM for `usb0`. Windows 11 has inbox drivers for both.
When Windows first enumerates the composite gadget, it may assign a different
COM number. Identify the serial function in Device Manager before opening it.

Build the kernel with the native configuration. From this directory, pack a
copy of the Ubuntu initramfs with `python3 pack.py BASELINE.cpio.gz OUTPUT.cpio.gz`.
Use that output with the normal BOOT-only packaging and rollback tools.

The [Ubuntu rootfs setup](../README.md) installs the USB network and
`ss7e-monitor-usb.socket` alongside the Wi-Fi socket. The USB network
advertises one DHCP lease at `192.168.77.1/30` without a default gateway or
DNS server. Use that address without a gateway for manual host configuration.
Open `https://192.168.77.2:8443/` with the dashboard credentials. Verify
the certificate for each connection separately. Existing installations
may use different certificates on USB and Wi-Fi.

With Wi-Fi disconnected, verify the HTTPS response, authentication, and that
the USB serial shell accepts commands. Repeat after unplugging and reconnecting
the USB cable.
